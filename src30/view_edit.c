// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Edit task view. Implements Photo Edit (live non-destructive draft over a scaled preview, crop,
// perspective corners, document detection, straighten, 9 colour adjustments, live RGB histogram with tone handles,
// before-and-after compare, side-by-side preview, filmstrip, and Save/Save as with 5 formats and HDR notices) and
// Media Edit / Play (transport, trim handles, mute, rotate, repair, and lossless FFmpeg packet-copy Save/Save as).
// Photo and media edit behavior carry forward TaskEdit.cpp and TaskMedia.cpp, respectively.

#include "view_edit.h"

#include "app.h"
#include "app_colors.h"
#include "app_commands.h"
#include "app_diagnostics.h"
#include "app_internal.h"
#include "app_settings.h"
#include "app_theme.h"
#include "app_undo.h"
#include "app_util.h"
#include "av_player.h"
#include "files.h"
#include "iw3_async.h"
#include "media_edit.h"
#include "model.h"
#include "ui_dialog.h"
#include "view_items_internal.h"

#include "libdesktop/draw/list.h"
#include "libdesktop/draw/surface.h"
#include "libdesktop/draw/text.h"
#include "libdesktop/draw/textures.h"
#include "libdesktop/platform/dialogs.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/text/number.h"
#include "libdesktop/text/strings.h"
#include "libdesktop/ui/def.h"
#include "libdesktop/ui/event.h"
#include "libdesktop/ui/theme.h"
#include "libdesktop/ui/window.h"

#include <float.h>
#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* ---- Constants ----------------------------------------------------------------------------------------------- */

enum
{
	IW3_EDIT_PREVIEW_LIMIT = 2400,
	IW3_EDIT_STRIP_TILE = 132,
	IW3_EDIT_STRIP_PICTURE = 128,
	IW3_EDIT_STRIP_MAX_H = 150,
	IW3_EDIT_STRIP_MIN_H = 82,
	IW3_EDIT_STRIP_RAIL = 14,
	IW3_EDIT_AV_MAX_UNDO = 64,
	IW3_EDIT_HISTOGRAM_PLOT_H = 60,
	IW3_EDIT_HISTOGRAM_TRACK_H = 18,
	IW3_EDIT_HISTOGRAM_PAD = 7,
	IW3_EDIT_SCRUBBER_HEIGHT = 64
};

static const double IW3_EDIT_TONE_NEUTRAL[3] = {0.2, 0.5, 0.8};

/* ---- Control IDs --------------------------------------------------------------------------------------------- */

enum
{
	ID_EDIT_MAIN_SWITCH = 1,
	ID_EDIT_CANVAS,
	ID_EDIT_MEDIA_GROUP,
	ID_EDIT_MEDIA_CANVAS,
	ID_EDIT_SCRUBBER_CANVAS,
	ID_EDIT_PANEL_SCROLL,
	ID_EDIT_CARD_TITLE,
	ID_EDIT_CARD_DESC,

	/* Photo Straighten */
	ID_EDIT_GEO_GROUP,
	ID_EDIT_STRAIGHTEN_SLIDER,
	ID_EDIT_STRAIGHTEN_EDIT,
	ID_EDIT_PERSP_H_SLIDER,
	ID_EDIT_PERSP_H_EDIT,
	ID_EDIT_PERSP_V_SLIDER,
	ID_EDIT_PERSP_V_EDIT,
	ID_EDIT_ROTATE_LEFT,
	ID_EDIT_ROTATE_RIGHT,
	ID_EDIT_AUTO_STRAIGHTEN,
	ID_EDIT_AUTO_DOCUMENT,
	ID_EDIT_PERSPECTIVE_BTN,
	ID_EDIT_CROP_BTN,
	ID_EDIT_RESET_CROP_BTN,
	ID_EDIT_RESET_GEO_BTN,

	/* Photo Colour */
	ID_EDIT_COLOR_DIVIDER,
	ID_EDIT_COLOR_GROUP,
	ID_EDIT_HISTOGRAM,
	ID_EDIT_VIBRANCE_SLIDER,
	ID_EDIT_VIBRANCE_EDIT,
	ID_EDIT_DARKS_SLIDER,
	ID_EDIT_DARKS_EDIT,
	ID_EDIT_MIDTONES_SLIDER,
	ID_EDIT_MIDTONES_EDIT,
	ID_EDIT_LIGHTS_SLIDER,
	ID_EDIT_LIGHTS_EDIT,
	ID_EDIT_CONTRAST_SLIDER,
	ID_EDIT_CONTRAST_EDIT,
	ID_EDIT_BRIGHTNESS_SLIDER,
	ID_EDIT_BRIGHTNESS_EDIT,
	ID_EDIT_SATURATION_SLIDER,
	ID_EDIT_SATURATION_EDIT,
	ID_EDIT_TEMPERATURE_SLIDER,
	ID_EDIT_TEMPERATURE_EDIT,
	ID_EDIT_TINT_SLIDER,
	ID_EDIT_TINT_EDIT,
	ID_EDIT_AUTO_COLOR,
	ID_EDIT_RESET_COLOR,

	/* Media Trim / Play */
	ID_EDIT_MEDIA_TRIM_GROUP,
	ID_EDIT_MEDIA_NOTE,
	ID_EDIT_TRIM_START,
	ID_EDIT_TRIM_END,
	ID_EDIT_TRIM_RESET,
	ID_EDIT_MEDIA_PLAY_GROUP,
	ID_EDIT_MEDIA_PLAY_BTN,
	ID_EDIT_MEDIA_PAUSE_BTN,
	ID_EDIT_MEDIA_STOP_BTN,
	ID_EDIT_MEDIA_SEEK_LABEL,
	ID_EDIT_MEDIA_SEEK_SLIDER,
	ID_EDIT_MEDIA_METADATA,
	ID_EDIT_MEDIA_VOLUME_SLIDER,
	ID_EDIT_REMOVE_SOUND,
	ID_EDIT_TURN_GROUP,
	ID_EDIT_TURN_LEFT,
	ID_EDIT_TURN_RIGHT,
	ID_EDIT_TURN_RESET,

	/* Save options */
	ID_EDIT_SAVE_DIVIDER,
	ID_EDIT_SAVE_GROUP,
	ID_EDIT_HDR_NOTICE,
	ID_EDIT_BACKUP_NOTE,
	ID_EDIT_INDEX_FIRST_CHECK,
	ID_EDIT_REPAIR_CHECK,
	ID_EDIT_QUALITY_GROUP,
	ID_EDIT_JPEG_QUALITY,
	ID_EDIT_JPEG_QUALITY_NUMBER,
	ID_EDIT_WEBP_QUALITY,
	ID_EDIT_WEBP_QUALITY_NUMBER,
	ID_EDIT_WEBP_LOSSLESS,
	ID_EDIT_JXL_QUALITY,
	ID_EDIT_JXL_QUALITY_NUMBER,
	ID_EDIT_JXL_LOSSLESS,
	ID_EDIT_AVIF_QUALITY,
	ID_EDIT_AVIF_QUALITY_NUMBER,
	ID_EDIT_AVIF_LOSSLESS,
	ID_EDIT_SPLIT,
	ID_EDIT_CARD_ICON
};

/* ---- Helpers ------------------------------------------------------------------------------------------------- */

static int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}

static double clamp_f64(double v, double lo, double hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}

static int32_t min_i32(int32_t a, int32_t b)
{
	return a < b ? a : b;
}

static int32_t max_i32(int32_t a, int32_t b)
{
	return a > b ? a : b;
}

static int32_t round_f64_i32(double v)
{
	return (int32_t)llround(v);
}

static inline int32_t rect_w(ld_rect r)
{
	return r.right - r.left;
}

static inline int32_t rect_h(ld_rect r)
{
	return r.bottom - r.top;
}

static inline ld_rect rect_xywh(int32_t x, int32_t y, int32_t w, int32_t h)
{
	return (ld_rect){x, y, x + w, y + h};
}

static bool recti_contains(ld_rect r, int32_t x, int32_t y)
{
	return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

static ld_rect fit_centered(ld_size content, ld_rect bounds)
{
	const int32_t bw = rect_w(bounds);
	const int32_t bh = rect_h(bounds);
	if (content.width <= 0 || content.height <= 0 || bw <= 0 || bh <= 0)
	{
		return rect_xywh(bounds.left, bounds.top, 0, 0);
	}
	const double sx = (double)bw / (double)content.width;
	const double sy = (double)bh / (double)content.height;
	const double s = sx < sy ? sx : sy;
	const int32_t w = max_i32(1, round_f64_i32((double)content.width * s));
	const int32_t h = max_i32(1, round_f64_i32((double)content.height * s));
	return rect_xywh(bounds.left + (bw - w) / 2, bounds.top + (bh - h) / 2, w, h);
}

static ld_rect scale_rect(ld_rect r, float scale)
{
	return (ld_rect){(int32_t)((float)r.left * scale), (int32_t)((float)r.top * scale),
	                 (int32_t)((float)r.right * scale), (int32_t)((float)r.bottom * scale)};
}

/* A rect in a canvas's own dips, where its pointer arrives, in the layer pixels its paint records in. */
static ld_rect canvas_px(const ui_paint_event* p, ld_rect r)
{
	return ld_rect_offset(scale_rect(r, p->scale), (ld_point){p->pixels.left, p->pixels.top});
}

static bool edit_format_writable(iw3_image_save_format fmt)
{
	const iw3_image_save_format_view formats = iw3_writable_image_formats();
	for (size_t i = 0; i < formats.len; ++i)
	{
		if (formats.p[i] == fmt)
		{
			return true;
		}
	}
	return false;
}

static bool edit_save_format_for_ext(dd_string ext, iw3_image_save_format* out)
{
	if (ext.len > 0 && ext.p[0] == '.')
	{
		ext = dd_string_make(ext.p + 1, ext.len - 1);
	}
	iw3_image_save_format fmt = IW3_SAVE_JPEG;
	if (iw3_text_ieq(ext, iw3_cs("jpg")) || iw3_text_ieq(ext, iw3_cs("jpeg")))
	{
		fmt = IW3_SAVE_JPEG;
	}
	else if (iw3_text_ieq(ext, iw3_cs("png")))
	{
		fmt = IW3_SAVE_PNG;
	}
	else if (iw3_text_ieq(ext, iw3_cs("webp")))
	{
		fmt = IW3_SAVE_WEBP;
	}
	else if (iw3_text_ieq(ext, iw3_cs("jxl")))
	{
		fmt = IW3_SAVE_JXL;
	}
	else if (iw3_text_ieq(ext, iw3_cs("avif")))
	{
		fmt = IW3_SAVE_AVIF;
	}
	else
	{
		return false;
	}
	if (!edit_format_writable(fmt))
	{
		return false;
	}
	if (out != NULL) *out = fmt;
	return true;
}

static bool edit_can_save(dd_string path)
{
	return edit_save_format_for_ext(sys_path_extension(path), NULL);
}

static void edit_scan_signal(dd_string path, bool* out_hdr, bool* out_gain_map, int32_t* out_bit_depth)
{
	*out_hdr = false;
	*out_gain_map = false;
	*out_bit_depth = 8;

	sys_open_mode mode;
	memset(&mode, 0, sizeof mode);
	mode.access = SYS_ACCESS_READ;
	mode.disposition = SYS_OPEN_EXISTING;
	mode.share = SYS_SHARE_READ | SYS_SHARE_WRITE | SYS_SHARE_DELETE;
	sys_file f;
	memset(&f, 0, sizeof f);
	if (sys_file_open(path, mode, &f, NULL) != DD_OK)
	{
		return;
	}
	const dd_file_reader reader = sys_file_reader(&f);
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);
	lf_scan_record rec;
	memset(&rec, 0, sizeof rec);
	dd_error err;
	memset(&err, 0, sizeof err);
	if (lf_scan(&reader, NULL, &scratch, &rec, &err) == DD_OK && lf_scan_has(&rec, LF_SCAN_SUCCESS))
	{
		*out_hdr = lf_scan_has(&rec, LF_SCAN_HDR);
		*out_gain_map = lf_scan_has(&rec, LF_SCAN_GAIN_MAP);
		if (rec.picture.bit_depth > 0)
		{
			*out_bit_depth = (int32_t)rec.picture.bit_depth;
		}
	}
	dd_arena_free(&scratch);
	sys_file_close(&f);
}

static pf_file_filters edit_picture_save_filters(pf_file_filter out[5])
{
	static const pf_file_filter k_filters[5] = {
		{.name = DD_STR("JPEG"), .patterns = DD_STR("*.jpg;*.jpeg")},
		{.name = DD_STR("PNG"), .patterns = DD_STR("*.png")},
		{.name = DD_STR("WebP"), .patterns = DD_STR("*.webp")},
		{.name = DD_STR("JPEG XL"), .patterns = DD_STR("*.jxl")},
		{.name = DD_STR("AVIF"), .patterns = DD_STR("*.avif")},
	};
	for (size_t i = 0; i < 5; ++i)
	{
		out[i] = k_filters[i];
	}
	return (pf_file_filters){out, 5};
}

/* ---- Pure Public Helpers ------------------------------------------------------------------------------------- */

dd_string iw3_proposed_edit_path(dd_string source, bool (*exists)(void* ctx, dd_string path), void* exists_ctx,
                                 dd_slice_u8 out)
{
	if (out.p == NULL || out.len == 0)
	{
		return (dd_string){NULL, 0};
	}
	out.p[0] = 0;
	const dd_string fname = sys_path_file_name(source);
	if (source.len == 0 || fname.len == 0)
	{
		return (dd_string){out.p, 0};
	}
	const dd_string folder = sys_path_folder(source);
	const dd_string ext = sys_path_extension(source);
	dd_string stem = fname;
	if (ext.len > 0 && fname.len > ext.len)
	{
		stem.len = fname.len - ext.len;
	}

	const char sep = (char)iw3_path_separator();
	char candidate[IW3_PATH_CAP];
	snprintf(candidate, sizeof candidate, "%.*s%c%.*s-edit%.*s", (int)folder.len, (const char*)folder.p, sep,
	         (int)stem.len, (const char*)stem.p, (int)ext.len, (const char*)ext.p);
	if (exists == NULL || !exists(exists_ctx, iw3_cs(candidate)))
	{
		return iw3_text_copy(out, iw3_cs(candidate));
	}

	for (int32_t n = 2; n < 4096; ++n)
	{
		snprintf(candidate, sizeof candidate, "%.*s%c%.*s-edit %" PRId32 "%.*s", (int)folder.len, (const char*)folder.p,
		         sep, (int)stem.len, (const char*)stem.p, n, (int)ext.len, (const char*)ext.p);
		if (!exists(exists_ctx, iw3_cs(candidate)))
		{
			return iw3_text_copy(out, iw3_cs(candidate));
		}
	}
	return (dd_string){out.p, 0};
}

dd_string iw3_format_edit_adjustment(double value, dd_slice_u8 out)
{
	if (out.p == NULL || out.len == 0)
	{
		return (dd_string){NULL, 0};
	}
	char tmp[32];
	const int n = snprintf(tmp, sizeof tmp, "%.2f", value);
	if (n <= 0)
	{
		out.p[0] = 0;
		return (dd_string){out.p, 0};
	}
	const char* start = (strcmp(tmp, "-0.00") == 0) ? (tmp + 1) : tmp;
	return iw3_text_copy(out, iw3_cs(start));
}

dd_string iw3_format_trim_time(double seconds, dd_slice_u8 out)
{
	if (out.p == NULL || out.len == 0)
	{
		return (dd_string){NULL, 0};
	}
	const int64_t tenths = llround(fmax(0.0, seconds) * 10.0);
	const int64_t hours = tenths / 36000;
	const int64_t minutes = (tenths / 600) % 60;
	const int64_t rest = tenths % 600;
	char buf[48];
	if (hours > 0)
	{
		snprintf(buf, sizeof buf, "%" PRId64 ":%02" PRId64 ":%02" PRId64 ".%" PRId64, hours, minutes, rest / 10,
		         rest % 10);
	}
	else
	{
		snprintf(buf, sizeof buf, "%" PRId64 ":%02" PRId64 ".%" PRId64, minutes, rest / 10, rest % 10);
	}
	return iw3_text_copy(out, iw3_cs(buf));
}

dd_string iw3_edit_repair_report(int32_t skipped, double ended_at, dd_slice_u8 out)
{
	if (out.p == NULL || out.len == 0)
	{
		return (dd_string){NULL, 0};
	}
	out.p[0] = 0;
	iw3_text_copy(out, iw3_cs("The file is damaged. The copy keeps what could be read."));
	if (skipped > 0)
	{
		char line[128];
		snprintf(line, sizeof line, "\nDamaged parts left out: %" PRId32, skipped);
		iw3_text_append(out, iw3_cs(line));
	}
	if (ended_at >= 0.0)
	{
		char tbuf[48];
		char line[160];
		const dd_string tstr = iw3_format_trim_time(ended_at, dd_slice_of(tbuf, sizeof tbuf));
		snprintf(line, sizeof line, "\nThe copy ends at %.*s, where the file could be read no further.", (int)tstr.len,
		         (const char*)tstr.p);
		iw3_text_append(out, iw3_cs(line));
	}
	return iw3_text_of((dd_view_u8){out.p, out.len});
}

dd_string iw3_edit_photo_note(bool is_hdr, bool has_gain_map, int32_t bit_depth, dd_slice_u8 out)
{
	if (out.p == NULL || out.len == 0)
	{
		return (dd_string){NULL, 0};
	}
	out.p[0] = 0;
	if (is_hdr)
	{
		return iw3_text_copy(
			out,
			iw3_cs(
				"This photo is HDR. It is shown here in standard range; PNG, JPEG XL and AVIF Save as keep its HDR signal."));
	}
	if (has_gain_map)
	{
		return iw3_text_copy(
			out,
			iw3_cs("This photo carries an HDR gain map. Editing keeps the base photo but not the original gain map."));
	}
	if (bit_depth > 8)
	{
		char buf[160];
		snprintf(buf, sizeof buf, "This photo is %" PRId32 "-bit. PNG and JPEG XL keep it; AVIF keeps up to 12 bits.",
		         bit_depth);
		return iw3_text_copy(out, iw3_cs(buf));
	}
	return (dd_string){out.p, 0};
}

dd_string iw3_edit_save_loss(bool is_hdr, bool has_gain_map, int32_t bit_depth, dd_string destination, dd_slice_u8 out)
{
	if (out.p == NULL || out.len == 0)
	{
		return (dd_string){NULL, 0};
	}
	out.p[0] = 0;
	if (!is_hdr && !has_gain_map && bit_depth <= 8)
	{
		return (dd_string){out.p, 0};
	}
	const dd_string ext = sys_path_extension(destination);
	const bool is_png = iw3_text_ieq(ext, iw3_cs(".png"));
	const bool is_jxl = iw3_text_ieq(ext, iw3_cs(".jxl"));
	const bool is_avif = iw3_text_ieq(ext, iw3_cs(".avif"));
	const bool keeps_hdr = is_png || is_jxl || is_avif;
	char buf[256];
	if (is_hdr && !keeps_hdr)
	{
		snprintf(buf, sizeof buf, "%.*s files saved here will be standard range (SDR), discarding HDR. Save it anyway?",
		         (int)ext.len, (const char*)ext.p);
	}
	else if (has_gain_map)
	{
		snprintf(buf, sizeof buf, "%.*s files saved here will not keep the original HDR gain map. Save it anyway?",
		         (int)ext.len, (const char*)ext.p);
	}
	else if (bit_depth > 8 && (!keeps_hdr || (is_avif && bit_depth > 12)))
	{
		if (is_avif)
		{
			snprintf(buf, sizeof buf,
			         "AVIF writes at most 12 bits; this %" PRId32 "-bit photo will be reduced. Save it anyway?",
			         bit_depth);
		}
		else
		{
			snprintf(buf, sizeof buf,
			         "%.*s files saved here will round the %" PRId32 "-bit photo to 8 bits. Save it anyway?",
			         (int)ext.len, (const char*)ext.p, bit_depth);
		}
	}
	else
	{
		return (dd_string){out.p, 0};
	}
	return iw3_text_copy(out, iw3_cs(buf));
}

bool iw3_edit_offers_avif(dd_string source, bool is_hdr, bool has_gain_map, int32_t bit_depth)
{
	if (edit_can_save(source))
	{
		return false;
	}
	return (is_hdr || has_gain_map || bit_depth > 8) && edit_save_format_for_ext(iw3_cs(".avif"), NULL);
}

size_t iw3_edit_save_filters(dd_string source, bool offers_mp4, pf_file_filter out[2], char pattern_bufs[2][128])
{
	size_t count = 0;
	const dd_string ext = sys_path_extension(source);
	const dd_string mp4_ext = iw3_cs(".mp4");

	iw3_av_edit_format own;
	iw3_av_edit_format_init(&own);
	iw3_av_edit_format_of(ext, &own);
	if (own.extensions.count > 0 && count < 2)
	{
		size_t pos = 0;
		for (size_t i = 0; i < own.extensions.count; ++i)
		{
			const dd_string* e = (const dd_string*)iw3_array_at(&own.extensions, i);
			if (i > 0 && pos + 1 < 128)
			{
				pattern_bufs[count][pos++] = ';';
			}
			const int n = snprintf(pattern_bufs[count] + pos, 128 - pos, "*.%.*s", (int)e->len, (const char*)e->p);
			if (n > 0)
			{
				pos += (size_t)n;
			}
		}
		pattern_bufs[count][pos] = 0;
		out[count].name = own.name;
		out[count].patterns = iw3_cs(pattern_bufs[count]);
		++count;
	}
	iw3_av_edit_format_free(&own);

	if (offers_mp4 && !dd_string_eq(iw3_av_edit_muxer(ext), iw3_av_edit_muxer(mp4_ext)) && count < 2)
	{
		iw3_av_edit_format mp4;
		iw3_av_edit_format_init(&mp4);
		iw3_av_edit_format_of(mp4_ext, &mp4);
		if (mp4.extensions.count > 0)
		{
			size_t pos = 0;
			for (size_t i = 0; i < mp4.extensions.count; ++i)
			{
				const dd_string* e = (const dd_string*)iw3_array_at(&mp4.extensions, i);
				if (i > 0 && pos + 1 < 128)
				{
					pattern_bufs[count][pos++] = ';';
				}
				const int n = snprintf(pattern_bufs[count] + pos, 128 - pos, "*.%.*s", (int)e->len, (const char*)e->p);
				if (n > 0)
				{
					pos += (size_t)n;
				}
			}
			pattern_bufs[count][pos] = 0;
			out[count].name = mp4.name;
			out[count].patterns = iw3_cs(pattern_bufs[count]);
			++count;
		}
		iw3_av_edit_format_free(&mp4);
	}
	return count;
}

iw3_edit_histogram iw3_edit_histogram_from_image(const iw3_image* image)
{
	iw3_edit_histogram h;
	memset(&h, 0, sizeof h);
	if (image == NULL || image->pixels.width <= 0 || image->pixels.height <= 0)
	{
		return h;
	}
	const dd_image_view view = iw3_image_view(image);
	if (!draw_pixel_is_packed(view.format))
	{
		return h;
	}
	const size_t total = (size_t)view.width * (size_t)view.height;
	const size_t step = total > 16384 ? (total + 16383) / 16384 : 1;
	const size_t stride_px = (size_t)(view.stride / 4);
	const uint32_t* px = (const uint32_t*)view.pixels;
	for (size_t i = 0; i < total; i += step)
	{
		const size_t y = i / (size_t)view.width;
		const size_t x = i % (size_t)view.width;
		const uint32_t p = px[y * stride_px + x];
		if ((p >> 24) == 0)
		{
			continue;
		}
		++h.counts[0][(p >> 18) & 63];
		++h.counts[1][(p >> 10) & 63];
		++h.counts[2][(p >> 2) & 63];
		++h.samples;
	}
	return h;
}

uint32_t iw3_edit_histogram_peak(const iw3_edit_histogram* h)
{
	if (h == NULL)
	{
		return 1;
	}
	uint32_t peak = 1;
	for (int32_t c = 0; c < 3; ++c)
	{
		for (int32_t b = 0; b < IW3_EDIT_HISTOGRAM_LEVELS; ++b)
		{
			if (h->counts[c][b] > peak)
			{
				peak = h->counts[c][b];
			}
		}
	}
	return peak;
}

double iw3_edit_tone_handle_position(int32_t handle, int32_t value)
{
	const int32_t idx = clamp_i32(handle, 0, 2);
	return clamp_f64(IW3_EDIT_TONE_NEUTRAL[idx] + (double)value / 1000.0, 0.0, 1.0);
}

int32_t iw3_edit_tone_handle_value(int32_t handle, double position)
{
	const int32_t idx = clamp_i32(handle, 0, 2);
	return clamp_i32(round_f64_i32((position - IW3_EDIT_TONE_NEUTRAL[idx]) * 1000.0), -100, 100);
}

int32_t iw3_edit_compare_rest_x(int32_t picture_left, int32_t knob_diameter, int32_t margin, int32_t edge_gap)
{
	const int32_t radius = knob_diameter / 2;
	return max_i32(radius + edge_gap, picture_left - radius - margin);
}

/* ---- Module State & View Block ------------------------------------------------------------------------------- */

typedef struct iw3_av_draft_snapshot
{
	double trim_start;
	double trim_end;
	bool remove_sound;
	int32_t quarter_turns;
} iw3_av_draft_snapshot;

static bool av_draft_eq(iw3_av_draft_snapshot a, iw3_av_draft_snapshot b)
{
	return a.trim_start == b.trim_start && a.trim_end == b.trim_end && a.remove_sound == b.remove_sound &&
	       a.quarter_turns == b.quarter_turns;
}

typedef struct iw3_strip_entry
{
	dd_string path; /* interned */
	const iw3_image* image;
	draw_texture_ref texture;
	bool requested;
} iw3_strip_entry;

typedef enum iw3_edit_save_action
{
	IW3_EDIT_SAVE_NONE = 0,
	IW3_EDIT_SAVE_CURRENT,
	IW3_EDIT_SAVE_AS,
	IW3_EDIT_SAVE_NEXT,
	IW3_EDIT_SAVE_PREV,
	IW3_EDIT_SAVE_EXIT,
	IW3_EDIT_SAVE_CLOSE,
	IW3_EDIT_SAVE_SELECT_ITEM
} iw3_edit_save_action;

typedef struct iw3_photo_edit_version
{
	dd_string path;
	uint64_t view;
	uint64_t revision;
	uint64_t load;
} iw3_photo_edit_version;

typedef struct iw3_edit_view_block
{
	ui_view view;

	ui_switch_state main_switch;
	ui_canvas_state canvas;
	ui_box_state media_group;
	ui_canvas_state media_canvas;
	ui_canvas_state scrubber_canvas;

	ui_scroll_state panel_scroll;
	ui_split_state split;
	ui_box_state header;
	ui_canvas_state info_icon;
	ui_label_state card_title;
	char card_title_buf[32];
	ui_label_state card_desc;
	char card_desc_buf[512];

	/* Photo Straighten */
	ui_box_state geo_group;
	ui_slider_state straighten_slider;
	ui_edit_state straighten_edit;
	char straighten_buf[32];
	ui_slider_state persp_h_slider;
	ui_edit_state persp_h_edit;
	char persp_h_buf[32];
	ui_slider_state persp_v_slider;
	ui_edit_state persp_v_edit;
	char persp_v_buf[32];
	ui_button_state rotate_left_btn;
	ui_button_state rotate_right_btn;
	ui_button_state auto_straighten_btn;
	ui_button_state auto_document_btn;
	ui_button_state perspective_btn;
	ui_button_state crop_btn;
	ui_button_state reset_crop_btn;
	ui_button_state reset_geo_btn;

	/* Photo Colour */
	ui_separator_state color_divider;
	ui_box_state color_group;
	ui_canvas_state histogram_canvas;
	ui_slider_state vibrance_slider;
	ui_edit_state vibrance_edit;
	char vibrance_buf[32];
	ui_slider_state darks_slider;
	ui_edit_state darks_edit;
	char darks_buf[32];
	ui_slider_state midtones_slider;
	ui_edit_state midtones_edit;
	char midtones_buf[32];
	ui_slider_state lights_slider;
	ui_edit_state lights_edit;
	char lights_buf[32];
	ui_slider_state contrast_slider;
	ui_edit_state contrast_edit;
	char contrast_buf[32];
	ui_slider_state brightness_slider;
	ui_edit_state brightness_edit;
	char brightness_buf[32];
	ui_slider_state saturation_slider;
	ui_edit_state saturation_edit;
	char saturation_buf[32];
	ui_slider_state temperature_slider;
	ui_edit_state temperature_edit;
	char temperature_buf[32];
	ui_slider_state tint_slider;
	ui_edit_state tint_edit;
	char tint_buf[32];
	ui_button_state auto_color_btn;
	ui_button_state reset_color_btn;

	/* Media Trim / Play */
	ui_box_state media_trim_group;
	ui_label_state media_note_label;
	char media_note_buf[IW3_MESSAGE_CAP];
	ui_button_state trim_start_btn;
	ui_button_state trim_end_btn;
	ui_button_state trim_reset_btn;

	ui_box_state media_play_group;
	ui_button_state media_play_btn;
	ui_button_state media_pause_btn;
	ui_button_state media_stop_btn;
	ui_label_state media_seek_label;
	char media_seek_buf[128];
	ui_slider_state media_seek_slider;
	ui_label_state media_metadata_label;
	char media_metadata_buf[IW3_MESSAGE_CAP];

	ui_slider_state media_volume_slider;
	ui_check_state remove_sound_check;

	ui_box_state turn_group;
	ui_button_state turn_left_btn;
	ui_button_state turn_right_btn;
	ui_button_state turn_reset_btn;

	/* Save options */
	ui_separator_state save_divider;
	ui_box_state save_group;
	ui_label_state hdr_notice_label;
	char hdr_notice_buf[IW3_LINE_CAP];
	ui_label_state backup_note_label;
	char backup_note_buf[IW3_LINE_CAP];
	ui_check_state index_first_check;
	ui_check_state repair_check;
	ui_box_state quality_group;
	ui_slider_state jpeg_quality_slider;
	ui_number_state jpeg_quality_number;
	ui_slider_state webp_quality_slider;
	ui_number_state webp_quality_number;
	ui_check_state webp_lossless_check;
	ui_slider_state jxl_quality_slider;
	ui_number_state jxl_quality_number;
	ui_check_state jxl_lossless_check;
	ui_slider_state avif_quality_slider;
	ui_number_state avif_quality_number;
	ui_check_state avif_lossless_check;
	ui_label_state static_labels[21];
} iw3_edit_view_block;

typedef struct iw3_edit_view_module
{
	iw3_edit_view_block block;
	bool initialized;

	ld_size extent;
	char title[IW3_LINE_CAP];
	char status[IW3_LINE_CAP];

	/* Targets & filmstrip */
	iw3_array targets;       /* dd_string (interned) */
	iw3_array strip_entries; /* iw3_strip_entry */
	size_t index;
	size_t strip_first;
	size_t strip_shown;
	int32_t strip_hot;
	int32_t strip_height;
	int32_t strip_grab;
	bool strip_resize_hot;
	bool strip_scroll_hot;
	bool strip_resizing;
	bool strip_scrolling;
	uint64_t strip_generation;
	ld_rect strip_bounds;
	ld_rect strip_track;
	ld_rect photo_bounds;
	ld_rect image_bounds;

	/* Current item */
	dd_string path; /* interned */
	bool is_av_mode;
	bool av_editing;

	/* Photo Edit state */
	const iw3_image* source;           /* retained */
	const iw3_image* rendered_preview; /* retained */
	iw3_preview_source preview_source;
	iw3_image_edits edits;
	iw3_image_edits rendered_edits;
	ld_size rendered_source_size;
	bool rendered_cropped;
	iw3_edit_history history;
	iw3_file_snapshot source_snapshot;
	bool has_source_snapshot;
	uint8_t source_digest[32];
	bool has_source_digest;
	bool source_hdr;
	bool source_gain_map;
	int32_t source_bit_depth;
	bool loading;
	bool saving;
	bool show_result;
	bool comparing;
	bool dragging_compare;
	bool holding_compare;
	double comparison_pos;
	double before_compare_drag;
	ld_rect compare_handle_bounds;
	bool perspective_handles;
	iw3_crop_handle crop_drag;
	int32_t corner_drag;
	int32_t tone_handle;
	iw3_image_edits before_tone;
	ld_point drag_start;
	ld_rect drag_crop;
	iw3_image_edits before_drag;
	iw3_edit_histogram histogram;
	draw_texture_ref preview_texture;
	draw_texture_ref rendered_texture;
	uint64_t load_generation;

	/* Quality settings */
	int32_t jpeg_quality;
	int32_t webp_quality;
	bool webp_lossless;
	int32_t jxl_quality;
	bool jxl_lossless;
	int32_t avif_quality;
	bool avif_lossless;

	/* Media Edit / Play state */
	iw3_av_player* player;
	iw3_playback_status playback;
	iw3_av_edit_plan av_plan;
	iw3_av_edit_plan av_mp4_plan;
	iw3_av_edits av_edits;
	iw3_av_draft_snapshot av_undo[IW3_EDIT_AV_MAX_UNDO];
	size_t av_undo_count;
	iw3_av_draft_snapshot av_before_drag;
	bool inspecting_av;
	bool media_index_first;
	bool media_repair;
	int32_t unmuted_volume;
	int32_t scrubber_drag; /* 0: none, 1: start, 2: end, 3: playhead */
	float scrubber_grab;
	int64_t media_position_ticks;
	int64_t media_drag_ticks;
	bool resume_after_drag;
	ld_rect timeline_rect;
	ld_rect scrubber_rect;
	draw_texture_ref video_texture;
	uint32_t video_frame_gen;
	iw3_cancel metadata_cancel;
	uint32_t metadata_cancel_gen;
	iw3_cancel save_cancel;
	uint32_t save_cancel_gen;

	/* Pending dialogs / save */
	iw3_edit_save_action pending_action;
	iw3_photo_edit_version pending_close_version;
	uint64_t picker_token;
	uint64_t save_id;
	uint64_t av_revision;
	uint64_t photo_revision;
	char pending_dst_path[IW3_PATH_CAP];
	iw3_item pending_select_item;
	bool has_pending_select_item;
} iw3_edit_view_module;

/* Defined, with its view's definition, after it. */
static iw3_edit_view_module g_edit;
static uint64_t s_edit_request_id;
static bool s_auto_result_seen;
static bool s_auto_result_found;
static bool s_auto_result_current;

/* Forward declarations */
static void edit_load_photo(void);
static void edit_inspect_media(void);
static void edit_start_playback(void);
static void edit_populate_controls(void);
static void edit_update_panel_visibility(void);
static void edit_set_status_for_photo(void);
static void edit_set_status_for_media(void);
static void edit_finish_drag(bool cancel);
static bool edit_escape(iw3_view_state* s);
static bool edit_photo_canvas_pointer(const ui_input* in);
static void edit_start_save_as_dialog(iw3_edit_save_action after_select, dd_string suggested);
static void edit_save_current(iw3_edit_save_action next);
static bool edit_start_photo_save(dd_string dst, bool in_place, iw3_edit_save_action next_action);
static bool edit_start_media_save(dd_string dst, bool in_place, iw3_edit_save_action next_action);

static iw3_view_state* edit_vs(void)
{
	return iw3_view_state_instance();
}

static iw3_photo_edit_version edit_photo_version(void)
{
	return (iw3_photo_edit_version){g_edit.path, g_edit.block.view.generation, g_edit.photo_revision,
	                                g_edit.load_generation};
}

static bool edit_photo_version_current(iw3_photo_edit_version version)
{
	return iw3_frame_active_view() == IW3_VIEW_TYPE_EDIT && !g_edit.is_av_mode &&
	       version.view == g_edit.block.view.generation && version.revision == g_edit.photo_revision &&
	       version.load == g_edit.load_generation && dd_string_eq(version.path, g_edit.path);
}

static bool edit_pending_action_current(void)
{
	return g_edit.pending_action != IW3_EDIT_SAVE_CLOSE || edit_photo_version_current(g_edit.pending_close_version);
}

static void edit_ensure_init(void)
{
	if (g_edit.initialized)
	{
		return;
	}
	iw3_array_init(&g_edit.targets, sizeof(dd_string));
	iw3_array_init(&g_edit.strip_entries, sizeof(iw3_strip_entry));
	iw3_preview_source_init(&g_edit.preview_source);
	iw3_edit_history_init(&g_edit.history);
	iw3_image_edits_init(&g_edit.edits);
	iw3_image_edits_init(&g_edit.rendered_edits);
	iw3_av_edit_plan_init(&g_edit.av_plan);
	iw3_av_edit_plan_init(&g_edit.av_mp4_plan);
	g_edit.comparison_pos = 0.5;
	g_edit.before_compare_drag = 0.5;
	g_edit.corner_drag = -1;
	g_edit.tone_handle = -1;
	g_edit.strip_hot = -1;
	g_edit.strip_shown = SIZE_MAX;
	g_edit.source_bit_depth = 8;
	g_edit.jpeg_quality = 90;
	g_edit.webp_quality = 90;
	g_edit.jxl_quality = 90;
	g_edit.avif_quality = 80;
	g_edit.unmuted_volume = 100;
	g_edit.media_index_first = true;
	g_edit.initialized = true;
}

static void edit_set_status(dd_string text)
{
	iw3_text_copy(dd_slice_of(g_edit.status, sizeof g_edit.status), text);
	iw3_frame_invalidate_view(IW3_VIEW_INVALID_STATUS | IW3_VIEW_INVALID_COMMAND_STATE);
}

static void edit_release_tex(draw_texture_ref* tex)
{
	draw_textures* const textures = iw3_items_textures();
	if (tex->generation != 0 && textures != NULL)
	{
		draw_textures_remove(textures, *tex);
	}
	tex->index = 0;
	tex->generation = 0;
}

static void edit_clear_strip(void)
{
	for (size_t i = 0; i < g_edit.strip_entries.count; ++i)
	{
		iw3_strip_entry* e = (iw3_strip_entry*)iw3_array_at(&g_edit.strip_entries, i);
		iw3_image_release(e->image);
		edit_release_tex(&e->texture);
	}
	iw3_array_clear(&g_edit.strip_entries);
	++g_edit.strip_generation;
	g_edit.strip_shown = SIZE_MAX;
	g_edit.strip_hot = -1;
}

static ld_size edit_original_size(void)
{
	if (g_edit.source == NULL)
	{
		return (ld_size){0, 0};
	}
	return (ld_size){g_edit.source->pixels.width, g_edit.source->pixels.height};
}

static bool edit_valid_image(const iw3_image* img)
{
	return img != NULL && img->pixels.width > 0 && img->pixels.height > 0 &&
	       iw3_valid_pixels(img->pixels.width, img->pixels.height,
	                        (size_t)img->pixels.width * (size_t)img->pixels.height);
}

/* ---- Slider Binding Table ------------------------------------------------------------------------------------ */

typedef struct iw3_edit_slider_desc
{
	uint32_t slider_id;
	uint32_t edit_id;
	ui_slider_state* slider;
	ui_edit_state* edit;
	char* buf;
	size_t buf_cap;
	int32_t* val;
	int32_t min_val;
	int32_t max_val;
	bool is_tenths;
} iw3_edit_slider_desc;

static void edit_get_sliders(iw3_edit_slider_desc out[12])
{
	iw3_edit_view_block* b = &g_edit.block;
	const iw3_edit_slider_desc table[12] = {
		{ID_EDIT_STRAIGHTEN_SLIDER, ID_EDIT_STRAIGHTEN_EDIT, &b->straighten_slider, &b->straighten_edit,
	     b->straighten_buf, sizeof b->straighten_buf, &g_edit.edits.straighten, -449, 449, true},
		{ID_EDIT_PERSP_H_SLIDER, ID_EDIT_PERSP_H_EDIT, &b->persp_h_slider, &b->persp_h_edit, b->persp_h_buf,
	     sizeof b->persp_h_buf, &g_edit.edits.perspective_horizontal, -60, 60, false},
		{ID_EDIT_PERSP_V_SLIDER, ID_EDIT_PERSP_V_EDIT, &b->persp_v_slider, &b->persp_v_edit, b->persp_v_buf,
	     sizeof b->persp_v_buf, &g_edit.edits.perspective_vertical, -60, 60, false},
		{ID_EDIT_VIBRANCE_SLIDER, ID_EDIT_VIBRANCE_EDIT, &b->vibrance_slider, &b->vibrance_edit, b->vibrance_buf,
	     sizeof b->vibrance_buf, &g_edit.edits.vibrance, -100, 100, false},
		{ID_EDIT_DARKS_SLIDER, ID_EDIT_DARKS_EDIT, &b->darks_slider, &b->darks_edit, b->darks_buf, sizeof b->darks_buf,
	     &g_edit.edits.darks, -100, 100, false},
		{ID_EDIT_MIDTONES_SLIDER, ID_EDIT_MIDTONES_EDIT, &b->midtones_slider, &b->midtones_edit, b->midtones_buf,
	     sizeof b->midtones_buf, &g_edit.edits.midtones, -100, 100, false},
		{ID_EDIT_LIGHTS_SLIDER, ID_EDIT_LIGHTS_EDIT, &b->lights_slider, &b->lights_edit, b->lights_buf,
	     sizeof b->lights_buf, &g_edit.edits.lights, -100, 100, false},
		{ID_EDIT_CONTRAST_SLIDER, ID_EDIT_CONTRAST_EDIT, &b->contrast_slider, &b->contrast_edit, b->contrast_buf,
	     sizeof b->contrast_buf, &g_edit.edits.contrast, -100, 100, false},
		{ID_EDIT_BRIGHTNESS_SLIDER, ID_EDIT_BRIGHTNESS_EDIT, &b->brightness_slider, &b->brightness_edit,
	     b->brightness_buf, sizeof b->brightness_buf, &g_edit.edits.brightness, -100, 100, false},
		{ID_EDIT_SATURATION_SLIDER, ID_EDIT_SATURATION_EDIT, &b->saturation_slider, &b->saturation_edit,
	     b->saturation_buf, sizeof b->saturation_buf, &g_edit.edits.saturation, -100, 100, false},
		{ID_EDIT_TEMPERATURE_SLIDER, ID_EDIT_TEMPERATURE_EDIT, &b->temperature_slider, &b->temperature_edit,
	     b->temperature_buf, sizeof b->temperature_buf, &g_edit.edits.temperature, -100, 100, false},
		{ID_EDIT_TINT_SLIDER, ID_EDIT_TINT_EDIT, &b->tint_slider, &b->tint_edit, b->tint_buf, sizeof b->tint_buf,
	     &g_edit.edits.tint, -100, 100, false},
	};
	memcpy(out, table, sizeof table);
}

static void sync_slider_desc(const iw3_edit_slider_desc* d)
{
	char expected[32];
	if (d->is_tenths)
	{
		snprintf(expected, sizeof expected, "%.1f", (double)(*d->val) / 10.0);
	}
	else
	{
		snprintf(expected, sizeof expected, "%" PRId32, *d->val);
	}
	if (strcmp(d->buf, expected) != 0)
	{
		iw3_text_copy((dd_slice_u8){(uint8_t*)d->buf, d->buf_cap}, iw3_cs(expected));
		if (ui_view_shown(&g_edit.block.view))
		{
			ui_update(&g_edit.block.view, d->edit_id);
		}
	}
	if ((int32_t)llround(d->slider->value) != *d->val)
	{
		d->slider->value = (double)(*d->val);
		if (ui_view_shown(&g_edit.block.view))
		{
			ui_update(&g_edit.block.view, d->slider_id);
		}
	}
}

/* ---- Queries ------------------------------------------------------------------------------------------------- */

bool iw3_edit_view_is_photo(void)
{
	return !g_edit.is_av_mode && edit_valid_image(g_edit.source);
}

bool iw3_edit_view_can_edit_pixels(void)
{
	return iw3_edit_view_is_photo();
}

bool iw3_edit_view_is_av_mode(void)
{
	return g_edit.is_av_mode;
}

bool iw3_edit_view_edits_av(void)
{
	return g_edit.is_av_mode && g_edit.av_editing && g_edit.av_plan.can_edit && !g_edit.inspecting_av;
}

bool iw3_edit_view_has_changes(void)
{
	if (g_edit.is_av_mode)
	{
		return g_edit.av_editing && iw3_av_edits_has_changes(&g_edit.av_edits);
	}
	return !iw3_image_edits_is_empty(&g_edit.edits);
}

bool iw3_edit_view_can_save(void)
{
	if (g_edit.saving || g_edit.loading)
	{
		return false;
	}
	if (g_edit.is_av_mode)
	{
		return iw3_edit_view_edits_av() && (iw3_av_edits_has_changes(&g_edit.av_edits) || g_edit.media_repair);
	}
	return iw3_edit_view_is_photo() && !iw3_image_edits_is_empty(&g_edit.edits);
}

bool iw3_edit_view_can_save_as(void)
{
	if (g_edit.saving || g_edit.loading)
	{
		return false;
	}
	if (g_edit.is_av_mode)
	{
		return iw3_edit_view_edits_av();
	}
	return iw3_edit_view_is_photo();
}

bool iw3_edit_view_can_undo(void)
{
	if (g_edit.saving || g_edit.loading)
	{
		return false;
	}
	if (g_edit.is_av_mode)
	{
		return g_edit.av_editing && (g_edit.scrubber_drag != 0 || g_edit.av_undo_count > 0);
	}
	return g_edit.dragging_compare || g_edit.crop_drag != IW3_CROP_HANDLE_NONE || g_edit.corner_drag >= 0 ||
	       g_edit.tone_handle >= 0 || iw3_edit_history_can_undo(&g_edit.history);
}

bool iw3_edit_view_can_redo(void)
{
	if (g_edit.saving || g_edit.loading || g_edit.is_av_mode)
	{
		return false;
	}
	return iw3_edit_history_can_redo(&g_edit.history);
}

bool iw3_edit_view_can_step(void)
{
	return !g_edit.is_av_mode && !g_edit.saving && !g_edit.loading && g_edit.targets.count > 1;
}

bool iw3_edit_view_can_view(void)
{
	return !g_edit.saving && !g_edit.loading && iw3_edit_view_is_photo();
}

bool iw3_edit_view_can_play(void)
{
	return g_edit.is_av_mode && g_edit.player != NULL && !g_edit.saving;
}

bool iw3_edit_view_can_mute(void)
{
	return g_edit.is_av_mode && g_edit.player != NULL;
}

bool iw3_edit_view_muted(void)
{
	return g_edit.block.media_volume_slider.value <= 0.0;
}

bool iw3_edit_view_can_cancel_save(void)
{
	return g_edit.saving && g_edit.is_av_mode && !iw3_cancelled(&g_edit.save_cancel, g_edit.save_cancel_gen);
}

bool iw3_edit_view_previewing(void)
{
	return g_edit.show_result && !g_edit.comparing;
}

bool iw3_edit_view_comparing(void)
{
	return g_edit.comparing;
}

bool iw3_edit_view_is_saving(void)
{
	return g_edit.saving;
}

bool iw3_edit_view_is_loading(void)
{
	return g_edit.loading || g_edit.inspecting_av;
}

const iw3_image_edits* iw3_edit_view_photo_edits(void)
{
	return &g_edit.edits;
}

iw3_av_edits iw3_edit_view_av_edits(void)
{
	return g_edit.av_edits;
}

/* ---- Panel Visibility & Population --------------------------------------------------------------------------- */

static void edit_update_hdr_notice(void)
{
	const dd_string note = iw3_edit_photo_note(g_edit.source_hdr, g_edit.source_gain_map, g_edit.source_bit_depth,
	                                           dd_slice_of(g_edit.block.hdr_notice_buf,
	                                                       sizeof g_edit.block.hdr_notice_buf));
	if (ui_view_shown(&g_edit.block.view))
	{
		ui_update(&g_edit.block.view, ID_EDIT_HDR_NOTICE);
		ui_show(&g_edit.block.view, ID_EDIT_HDR_NOTICE, note.len > 0);
	}
}

static void edit_update_media_note(void)
{
	dd_slice_u8 dst = dd_slice_of(g_edit.block.media_note_buf, sizeof g_edit.block.media_note_buf);
	if (g_edit.inspecting_av)
	{
		iw3_text_copy(dst, iw3_cs("Checking the media tracks..."));
	}
	else if (!g_edit.av_plan.readable)
	{
		iw3_text_copy(dst, iw3_cs("The media file could not be read."));
	}
	else if (!g_edit.av_plan.can_edit && !g_edit.av_mp4_plan.can_edit)
	{
		iw3_text_copy(dst, iw3_cs("This media format cannot be edited losslessly."));
	}
	else
	{
		if (g_edit.av_plan.duration > 0.0)
		{
			iw3_text_copy(
				dst,
				g_edit.av_plan.exact_start
					? iw3_cs(
						  "Drag the handles at each end of the scrubber to choose what is kept, or press I and O to start or end at the frame shown.")
					: iw3_cs(
						  "Drag the handles at each end of the scrubber to choose what is kept, or press I and O to start or end at the frame shown. The copy may start at the key frame before its start."));
		}
		else
		{
			iw3_text_copy(dst, iw3_cs("This file has no known duration. It can be copied, but not trimmed."));
		}
		if (g_edit.av_plan.dropped.count > 0)
		{
			iw3_text_append(dst, iw3_cs("\nStreams not supported by the target format will be omitted: "));
			for (size_t i = 0; i < g_edit.av_plan.dropped.count; ++i)
			{
				if (i > 0)
				{
					iw3_text_append(dst, iw3_cs(", "));
				}
				const dd_string* s = (const dd_string*)iw3_array_at(&g_edit.av_plan.dropped, i);
				iw3_text_append(dst, *s);
			}
		}
	}
	if (ui_view_shown(&g_edit.block.view))
	{
		ui_update(&g_edit.block.view, ID_EDIT_MEDIA_NOTE);
	}
}

static void edit_update_panel_visibility(void)
{
	if (!ui_view_shown(&g_edit.block.view))
	{
		return;
	}
	iw3_edit_view_block* b = &g_edit.block;
	const bool is_av = g_edit.is_av_mode;
	const bool av_edit = is_av && g_edit.av_editing;
	const bool av_play = is_av && !g_edit.av_editing;
	const bool can_copy = iw3_edit_view_edits_av();
	const bool can_trim = can_copy && g_edit.av_plan.duration > 0.0;
	const bool has_video = g_edit.inspecting_av || g_edit.av_plan.has_video;

	b->main_switch.shown = is_av ? 1u : 0u;
	ui_update(&b->view, ID_EDIT_MAIN_SWITCH);

	if (is_av)
	{
		iw3_text_copy(dd_slice_of(b->card_title_buf, sizeof b->card_title_buf),
		              av_edit ? iw3_cs("Edit") : sys_path_file_name(g_edit.path));
		iw3_text_copy(
			dd_slice_of(b->card_desc_buf, sizeof b->card_desc_buf),
			av_edit
				? iw3_cs(
					  "Lossless editing: the video and sound are copied into a new file without being re-encoded, so nothing is lost - in the format of the file they came from where it can hold the result, or as MP4. Save replaces the original (recoverable with Undo), and Save as with no changes writes a rebuilt copy. Nothing is written to disk until you save.")
				: iw3_cs("Space: play/pause. F7: mute/unmute. Left/Right: seek 5 seconds."));
	}
	else
	{
		iw3_text_copy(dd_slice_of(b->card_title_buf, sizeof b->card_title_buf), iw3_cs("Edit"));
		iw3_text_copy(
			dd_slice_of(b->card_desc_buf, sizeof b->card_desc_buf),
			iw3_cs(
				"Adjust the crop, rotation, perspective, and colour of a photo. Nothing is written to disk until you save."));
	}
	iw3_text_copy(dd_slice_of(b->backup_note_buf, sizeof b->backup_note_buf),
	              av_edit
	                  ? iw3_cs("Save replaces the original (recoverable with Undo). Save as writes a separate file.")
	                  : iw3_cs("Save keeps the original beside the edited photo. Save as writes a separate file."));
	ui_update(&b->view, ID_EDIT_CARD_TITLE);
	ui_update(&b->view, ID_EDIT_CARD_DESC);
	ui_update(&b->view, ID_EDIT_BACKUP_NOTE);

	/* Photo sections */
	ui_show(&b->view, ID_EDIT_GEO_GROUP, !is_av);
	ui_show(&b->view, ID_EDIT_COLOR_DIVIDER, !is_av);
	ui_show(&b->view, ID_EDIT_COLOR_GROUP, !is_av);

	/* Media Edit / Play sections */
	ui_show(&b->view, ID_EDIT_MEDIA_TRIM_GROUP, av_edit);
	ui_show(&b->view, ID_EDIT_MEDIA_PLAY_GROUP, av_play);
	ui_show(&b->view, ID_EDIT_REMOVE_SOUND, av_edit && has_video);
	ui_show(&b->view, ID_EDIT_TURN_GROUP, av_edit && has_video);

	/* Save options */
	ui_show(&b->view, ID_EDIT_SAVE_DIVIDER, !is_av || av_edit);
	ui_show(&b->view, ID_EDIT_SAVE_GROUP, !is_av || av_edit);
	ui_show(&b->view, ID_EDIT_INDEX_FIRST_CHECK, av_edit);
	ui_show(&b->view, ID_EDIT_REPAIR_CHECK, av_edit);
	ui_show(&b->view, ID_EDIT_QUALITY_GROUP, !is_av);

	if (!is_av)
	{
		b->perspective_btn.checked = g_edit.perspective_handles ? (uint8_t)1 : (uint8_t)0;
		b->crop_btn.checked = g_edit.perspective_handles ? (uint8_t)0 : (uint8_t)1;
		ui_update(&b->view, ID_EDIT_PERSPECTIVE_BTN);
		ui_update(&b->view, ID_EDIT_CROP_BTN);

		const bool interactive = !g_edit.loading && !g_edit.saving && edit_valid_image(g_edit.source);
		ui_enable(&b->view, ID_EDIT_GEO_GROUP, interactive);
		ui_enable(&b->view, ID_EDIT_COLOR_GROUP, interactive);
		ui_enable(&b->view, ID_EDIT_JPEG_QUALITY, interactive);
		ui_enable(&b->view, ID_EDIT_JPEG_QUALITY_NUMBER, interactive);
		ui_enable(&b->view, ID_EDIT_WEBP_QUALITY, interactive && !g_edit.webp_lossless);
		ui_enable(&b->view, ID_EDIT_WEBP_QUALITY_NUMBER, interactive && !g_edit.webp_lossless);
		ui_enable(&b->view, ID_EDIT_WEBP_LOSSLESS, interactive);
		ui_enable(&b->view, ID_EDIT_JXL_QUALITY, interactive && !g_edit.jxl_lossless);
		ui_enable(&b->view, ID_EDIT_JXL_QUALITY_NUMBER, interactive && !g_edit.jxl_lossless);
		ui_enable(&b->view, ID_EDIT_JXL_LOSSLESS, interactive);
		ui_enable(&b->view, ID_EDIT_AVIF_QUALITY, interactive && !g_edit.avif_lossless);
		ui_enable(&b->view, ID_EDIT_AVIF_QUALITY_NUMBER, interactive && !g_edit.avif_lossless);
		ui_enable(&b->view, ID_EDIT_AVIF_LOSSLESS, interactive);
	}
	else if (av_edit)
	{
		ui_enable(&b->view, ID_EDIT_TRIM_START, can_trim);
		ui_enable(&b->view, ID_EDIT_TRIM_END, can_trim);
		ui_enable(&b->view, ID_EDIT_TRIM_RESET, can_trim && iw3_av_edits_is_trimmed(&g_edit.av_edits));
		ui_enable(&b->view, ID_EDIT_REMOVE_SOUND, can_copy && g_edit.av_plan.has_video && g_edit.av_plan.has_audio);
		ui_enable(&b->view, ID_EDIT_TURN_LEFT, can_copy && g_edit.av_plan.can_rotate);
		ui_enable(&b->view, ID_EDIT_TURN_RIGHT, can_copy && g_edit.av_plan.can_rotate);
		ui_enable(&b->view, ID_EDIT_TURN_RESET, can_copy && iw3_av_edits_is_turned(&g_edit.av_edits));
		ui_enable(&b->view, ID_EDIT_INDEX_FIRST_CHECK,
		          can_copy && (g_edit.av_plan.can_index_first || g_edit.av_plan.can_rotate));
		ui_enable(&b->view, ID_EDIT_REPAIR_CHECK, can_copy);
		edit_update_media_note();
	}
}

static void edit_populate_controls(void)
{
	edit_ensure_init();
	iw3_edit_view_block* b = &g_edit.block;
	const iw3_settings* st = iw3_setting();
	g_edit.jpeg_quality = clamp_i32(st->edit.jpeg_quality > 0 ? st->edit.jpeg_quality : 90, 1, 100);
	g_edit.webp_quality = clamp_i32(st->edit.webp_quality > 0 ? st->edit.webp_quality : 90, 1, 100);
	g_edit.webp_lossless = st->edit.webp_lossless;
	g_edit.jxl_quality = clamp_i32(st->edit.jxl_quality > 0 ? st->edit.jxl_quality : 90, 1, 100);
	g_edit.jxl_lossless = st->edit.jxl_lossless;
	g_edit.avif_quality = clamp_i32(st->edit.avif_quality > 0 ? st->edit.avif_quality : 80, 1, 100);
	g_edit.avif_lossless = st->edit.avif_lossless;
	g_edit.media_index_first = st->edit.media_index_first;
	g_edit.media_repair = st->edit.media_repair;

	iw3_edit_slider_desc sliders[12];
	edit_get_sliders(sliders);
	for (int32_t i = 0; i < 12; ++i)
	{
		sync_slider_desc(&sliders[i]);
	}

	b->remove_sound_check.value = g_edit.av_edits.remove_audio ? UI_CHECK_ON : UI_CHECK_OFF;
	b->index_first_check.value = g_edit.media_index_first ? UI_CHECK_ON : UI_CHECK_OFF;
	b->repair_check.value = g_edit.media_repair ? UI_CHECK_ON : UI_CHECK_OFF;
	b->jpeg_quality_slider.value = (double)g_edit.jpeg_quality;
	b->jpeg_quality_number.value = (double)g_edit.jpeg_quality;
	b->webp_quality_slider.value = (double)g_edit.webp_quality;
	b->webp_quality_number.value = (double)g_edit.webp_quality;
	b->webp_lossless_check.value = g_edit.webp_lossless ? UI_CHECK_ON : UI_CHECK_OFF;
	b->jxl_quality_slider.value = (double)g_edit.jxl_quality;
	b->jxl_quality_number.value = (double)g_edit.jxl_quality;
	b->jxl_lossless_check.value = g_edit.jxl_lossless ? UI_CHECK_ON : UI_CHECK_OFF;
	b->avif_quality_slider.value = (double)g_edit.avif_quality;
	b->avif_quality_number.value = (double)g_edit.avif_quality;
	b->avif_lossless_check.value = g_edit.avif_lossless ? UI_CHECK_ON : UI_CHECK_OFF;

	edit_update_hdr_notice();
	edit_update_panel_visibility();
	if (ui_view_shown(&b->view))
	{
		ui_update_view(&b->view);
	}
}

static void edit_sync_quality(uint32_t slider_id, uint32_t number_id, ui_slider_state* slider, ui_number_state* number,
                              int32_t value)
{
	slider->value = (double)value;
	number->value = (double)value;
	ui_update(&g_edit.block.view, slider_id);
	ui_update(&g_edit.block.view, number_id);
}

static void edit_persist_options(void)
{
	iw3_settings* st = iw3_setting();
	st->edit.jpeg_quality = g_edit.jpeg_quality;
	st->edit.webp_quality = g_edit.webp_quality;
	st->edit.webp_lossless = g_edit.webp_lossless;
	st->edit.jxl_quality = g_edit.jxl_quality;
	st->edit.jxl_lossless = g_edit.jxl_lossless;
	st->edit.avif_quality = g_edit.avif_quality;
	st->edit.avif_lossless = g_edit.avif_lossless;
	st->edit.media_index_first = g_edit.media_index_first;
	st->edit.media_repair = g_edit.media_repair;
	iw3_frame_invalidate_view(IW3_VIEW_INVALID_OPTIONS_SAVE);
}

/* ---- Status Updates ------------------------------------------------------------------------------------------ */

static void edit_set_status_for_photo(void)
{
	if (g_edit.path.len == 0)
	{
		edit_set_status(iw3_cs("No editable photo."));
		return;
	}
	const dd_string fname = sys_path_file_name(g_edit.path);
	char buf[IW3_LINE_CAP];
	if (g_edit.loading)
	{
		snprintf(buf, sizeof buf, "Loading %.*s...", (int)fname.len, (const char*)fname.p);
		edit_set_status(iw3_cs(buf));
		return;
	}
	if (!edit_valid_image(g_edit.source))
	{
		snprintf(buf, sizeof buf, "%.*s could not be decoded.", (int)fname.len, (const char*)fname.p);
		edit_set_status(iw3_cs(buf));
		return;
	}
	const ld_size orig = edit_original_size();
	const ld_size frame = iw3_transformed_size(orig, &g_edit.edits);
	const ld_rect crop = iw3_effective_crop(orig, &g_edit.edits);
	const int32_t w = rect_w(crop) > 0 ? rect_w(crop) : frame.width;
	const int32_t h = rect_h(crop) > 0 ? rect_h(crop) : frame.height;
	snprintf(buf, sizeof buf, "%.*s - %zu of %zu - %" PRId32 " x %" PRId32 "%s", (int)fname.len, (const char*)fname.p,
	         g_edit.index + 1, g_edit.targets.count > 0 ? g_edit.targets.count : (size_t)1, w, h,
	         iw3_edit_view_has_changes() ? " - modified" : "");
	edit_set_status(iw3_cs(buf));
}

static void edit_set_status_for_media(void)
{
	if (g_edit.saving)
	{
		return;
	}
	if (!g_edit.av_editing)
	{
		const dd_string fname = sys_path_file_name(g_edit.path);
		const char* st_text = "Closed";
		switch (g_edit.playback.state)
		{
		case IW3_PLAYBACK_OPENING: st_text = "Opening media..."; break;
		case IW3_PLAYBACK_READY: st_text = "Ready"; break;
		case IW3_PLAYBACK_PLAYING: st_text = "Playing"; break;
		case IW3_PLAYBACK_PAUSED: st_text = "Paused"; break;
		case IW3_PLAYBACK_STOPPED: st_text = "Stopped"; break;
		case IW3_PLAYBACK_ENDED: st_text = "Finished"; break;
		case IW3_PLAYBACK_ERROR: st_text = g_edit.playback.error; break;
		case IW3_PLAYBACK_CLOSED: st_text = "Closed"; break;
		}
		char buf[IW3_LINE_CAP];
		if (g_edit.playback.state == IW3_PLAYBACK_ERROR)
		{
			iw3_text_copy(dd_slice_of(buf, sizeof buf), iw3_cs(st_text));
		}
		else if (g_edit.playback.notice[0] != 0)
		{
			snprintf(buf, sizeof buf, "%.256s - %.*s - %.500s", st_text, (int)fname.len, (const char*)fname.p,
			         g_edit.playback.notice);
		}
		else
		{
			snprintf(buf, sizeof buf, "%.256s - %.*s", st_text, (int)fname.len, (const char*)fname.p);
		}
		edit_set_status(iw3_cs(buf));
		return;
	}
	if (g_edit.inspecting_av)
	{
		edit_set_status(iw3_cs("Checking media streams and verifying the original..."));
		return;
	}
	if (!g_edit.av_plan.readable || (!g_edit.av_plan.can_edit && !g_edit.av_mp4_plan.can_edit))
	{
		edit_set_status(iw3_cs(g_edit.av_plan.readable ? "This media format cannot be edited losslessly."
		                                               : "The media file is not available."));
		return;
	}
	char buf[IW3_LINE_CAP];
	dd_slice_u8 dst = dd_slice_of(buf, sizeof buf);
	iw3_text_copy(dst, sys_path_file_name(g_edit.path));
	if (iw3_av_edits_is_trimmed(&g_edit.av_edits))
	{
		const double end = g_edit.av_edits.end > 0.0 ? g_edit.av_edits.end : g_edit.av_plan.duration;
		char sbuf[48], ebuf[48], dbuf[48], part[192];
		const dd_string ss = iw3_format_trim_time(g_edit.av_edits.start, dd_slice_of(sbuf, sizeof sbuf));
		const dd_string es = iw3_format_trim_time(end, dd_slice_of(ebuf, sizeof ebuf));
		const dd_string ds = iw3_format_trim_time(end - g_edit.av_edits.start, dd_slice_of(dbuf, sizeof dbuf));
		snprintf(part, sizeof part, "  |  %.*s - %.*s (%.*s kept)", (int)ss.len, (const char*)ss.p, (int)es.len,
		         (const char*)es.p, (int)ds.len, (const char*)ds.p);
		iw3_text_append(dst, iw3_cs(part));
	}
	if (g_edit.av_edits.remove_audio)
	{
		iw3_text_append(dst, iw3_cs("  |  No sound"));
	}
	if (iw3_av_edits_is_turned(&g_edit.av_edits))
	{
		char part[64];
		snprintf(part, sizeof part, "  |  Turn %" PRId32 " degrees",
		         ((g_edit.av_edits.quarter_turns % 4) + 4) % 4 * 90);
		iw3_text_append(dst, iw3_cs(part));
	}
	edit_set_status(iw3_cs(buf));
}

/* ---- Photo Async Load & Filmstrip ---------------------------------------------------------------------------- */

typedef struct iw3_edit_photo_load_task
{
	dd_string path;
	uint64_t generation;
	const iw3_image* decoded;
	iw3_file_snapshot snapshot;
	bool has_snapshot;
	uint8_t digest[32];
	bool has_digest;
	bool hdr;
	bool gain_map;
	int32_t bit_depth;
} iw3_edit_photo_load_task;

/* Releases the heap task a disposable UI post carried when the post is dropped unrun. */
static void discard_task_block(dd_view_u8 payload, iw3_block_release_fn* release)
{
	void* block = NULL;
	if (payload.len == sizeof block)
	{
		memcpy(&block, payload.p, sizeof block);
	}
	if (block != NULL)
	{
		release(block);
	}
}

static void free_photo_load(void* block)
{
	iw3_edit_photo_load_task* task = block;
	iw3_image_release(task->decoded);
	dd_free(iw3_alloc(), task, sizeof *task);
}

static void discard_photo_load(dd_view_u8 payload)
{
	discard_task_block(payload, free_photo_load);
}

static void edit_photo_load_ui(dd_view_u8 payload);
static const iw3_disposable_task photo_load_ui_task = {edit_photo_load_ui, discard_photo_load};

static void edit_photo_load_ui(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_edit_photo_load_task*))
	{
		return;
	}
	iw3_edit_photo_load_task* task = NULL;
	memcpy(&task, payload.p, sizeof task);

	if (g_edit.load_generation == task->generation && dd_string_eq(g_edit.path, task->path))
	{
		g_edit.loading = false;
		iw3_image_release(g_edit.source);
		g_edit.source = task->decoded;
		task->decoded = NULL;
		g_edit.source_snapshot = task->snapshot;
		g_edit.has_source_snapshot = task->has_snapshot;
		memcpy(g_edit.source_digest, task->digest, sizeof g_edit.source_digest);
		g_edit.has_source_digest = task->has_digest;
		g_edit.source_hdr = task->hdr;
		g_edit.source_gain_map = task->gain_map;
		g_edit.source_bit_depth = task->bit_depth;
		iw3_preview_source_reset(&g_edit.preview_source);
		iw3_image_release(g_edit.rendered_preview);
		g_edit.rendered_preview = NULL;
		edit_release_tex(&g_edit.preview_texture);
		edit_release_tex(&g_edit.rendered_texture);
		g_edit.histogram = iw3_edit_histogram_from_image(g_edit.source);
		edit_populate_controls();
		edit_set_status_for_photo();
		if (ui_view_shown(&g_edit.block.view))
		{
			ui_update(&g_edit.block.view, ID_EDIT_CANVAS);
			ui_update(&g_edit.block.view, ID_EDIT_HISTOGRAM);
		}
		iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);
	}

	free_photo_load(task);
}

static void edit_photo_load_worker(void* block)
{
	iw3_edit_photo_load_task* task = block;

	if (iw3_snapshot_file(task->path, &task->snapshot) && task->snapshot.exists && !task->snapshot.directory &&
	    !task->snapshot.read_only)
	{
		task->has_snapshot = true;
		edit_scan_signal(task->path, &task->hdr, &task->gain_map, &task->bit_depth);
		task->decoded = iw3_load_shown_image(task->path, IW3_EDIT_PREVIEW_LIMIT, IW3_EDIT_PREVIEW_LIMIT);
		if (edit_valid_image(task->decoded))
		{
			task->has_digest = iw3_file_digest(task->path, NULL, 0, task->digest);
		}
		if (!iw3_matches_snapshot(task->path, &task->snapshot))
		{
			iw3_image_release(task->decoded);
			task->decoded = NULL;
		}
	}

	if (iw3_ui_post_disposable(&photo_load_ui_task, IW3_PAYLOAD(task)) != DD_OK)
	{
		free_photo_load(task);
	}
}

static void edit_load_photo(void)
{
	edit_ensure_init();
	edit_finish_drag(true);
	iw3_edit_history_clear(&g_edit.history);
	g_edit.perspective_handles = false;
	g_edit.comparing = false;
	g_edit.show_result = false;
	memset(&g_edit.histogram, 0, sizeof g_edit.histogram);
	g_edit.comparison_pos = 0.5;
	memset(&g_edit.image_bounds, 0, sizeof g_edit.image_bounds);
	++g_edit.load_generation;

	iw3_image_release(g_edit.source);
	g_edit.source = NULL;
	iw3_image_release(g_edit.rendered_preview);
	g_edit.rendered_preview = NULL;
	iw3_preview_source_reset(&g_edit.preview_source);
	edit_release_tex(&g_edit.preview_texture);
	edit_release_tex(&g_edit.rendered_texture);
	g_edit.has_source_snapshot = false;
	g_edit.has_source_digest = false;
	g_edit.source_hdr = false;
	g_edit.source_gain_map = false;
	g_edit.source_bit_depth = 8;

	if (g_edit.path.len == 0 || !iw3_is_editable_image(g_edit.path))
	{
		g_edit.loading = false;
		edit_populate_controls();
		edit_set_status(
			g_edit.path.len == 0
				? iw3_cs("No editable photo.")
				: iw3_cs("This file is no longer an editable photo. It may be read-only, missing or unsupported."));
		if (ui_view_shown(&g_edit.block.view))
		{
			ui_update(&g_edit.block.view, ID_EDIT_CANVAS);
		}
		return;
	}

	g_edit.loading = true;
	edit_populate_controls();
	edit_set_status_for_photo();

	iw3_edit_photo_load_task* task = (iw3_edit_photo_load_task*)dd_alloc(iw3_alloc(), sizeof *task);
	if (task == NULL)
	{
		g_edit.loading = false;
		return;
	}
	memset(task, 0, sizeof *task);
	task->path = g_edit.path;
	task->generation = g_edit.load_generation;
	task->bit_depth = 8;

	if (iw3_async_post_owned(IW3_QUEUE_IMAGE, edit_photo_load_worker, task, free_photo_load) != DD_OK)
	{
		g_edit.loading = false;
		edit_set_status(iw3_cs("The image worker is unavailable. Close Edit and try again."));
	}
}

typedef struct iw3_strip_thumb_task
{
	dd_string path;
	uint64_t generation;
	size_t item;
	const iw3_image* image;
} iw3_strip_thumb_task;

static void free_strip_thumb(void* block)
{
	iw3_strip_thumb_task* task = block;
	iw3_image_release(task->image);
	dd_free(iw3_alloc(), task, sizeof *task);
}

static void discard_strip_thumb(dd_view_u8 payload)
{
	discard_task_block(payload, free_strip_thumb);
}

static void edit_strip_thumb_ui(dd_view_u8 payload);
static const iw3_disposable_task strip_thumb_ui_task = {edit_strip_thumb_ui, discard_strip_thumb};

static void edit_strip_thumb_ui(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_strip_thumb_task*))
	{
		return;
	}
	iw3_strip_thumb_task* task = NULL;
	memcpy(&task, payload.p, sizeof task);

	if (g_edit.strip_generation == task->generation && task->item < g_edit.strip_entries.count)
	{
		iw3_strip_entry* e = (iw3_strip_entry*)iw3_array_at(&g_edit.strip_entries, task->item);
		iw3_image_release(e->image);
		e->image = task->image;
		task->image = NULL;
		if (ui_view_shown(&g_edit.block.view))
		{
			ui_update(&g_edit.block.view, ID_EDIT_CANVAS);
		}
	}

	free_strip_thumb(task);
}

static void edit_strip_thumb_worker(void* block)
{
	iw3_strip_thumb_task* task = block;

	task->image = iw3_load_thumbnail(task->path, IW3_EDIT_STRIP_PICTURE, IW3_EDIT_STRIP_PICTURE);

	if (iw3_ui_post_disposable(&strip_thumb_ui_task, IW3_PAYLOAD(task)) != DD_OK)
	{
		free_strip_thumb(task);
	}
}

static void edit_request_strip_picture(size_t item)
{
	if (item >= g_edit.strip_entries.count)
	{
		return;
	}
	iw3_strip_entry* e = (iw3_strip_entry*)iw3_array_at(&g_edit.strip_entries, item);
	if (e->requested || e->image != NULL)
	{
		return;
	}

	iw3_strip_thumb_task* task = (iw3_strip_thumb_task*)dd_alloc(iw3_alloc(), sizeof *task);
	if (task == NULL)
	{
		return;
	}
	memset(task, 0, sizeof *task);
	task->path = e->path;
	task->generation = g_edit.strip_generation;
	task->item = item;

	if (iw3_async_post_owned(IW3_QUEUE_THUMBNAIL, edit_strip_thumb_worker, task, free_strip_thumb) != DD_OK)
	{
		return;
	}
	e->requested = true;
}

/* ---- Media Inspect & Player ---------------------------------------------------------------------------------- */

typedef struct iw3_media_inspect_task
{
	dd_string path;
	uint32_t cancel_gen;
	iw3_file_snapshot snapshot;
	bool has_snapshot;
	uint8_t digest[32];
	bool has_digest;
	iw3_av_edit_plan plan;
	iw3_av_edit_plan mp4_plan;
} iw3_media_inspect_task;

static void free_media_inspection(void* block)
{
	iw3_media_inspect_task* task = block;
	iw3_av_edit_plan_free(&task->plan);
	iw3_av_edit_plan_free(&task->mp4_plan);
	dd_free(iw3_alloc(), task, sizeof *task);
}

static void discard_media_inspect(dd_view_u8 payload)
{
	discard_task_block(payload, free_media_inspection);
}

static void edit_media_inspect_ui(dd_view_u8 payload);
static const iw3_disposable_task media_inspect_ui_task = {edit_media_inspect_ui, discard_media_inspect};

static void edit_media_inspect_ui(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_media_inspect_task*))
	{
		return;
	}
	iw3_media_inspect_task* task = NULL;
	memcpy(&task, payload.p, sizeof task);

	if (!iw3_cancelled(&g_edit.metadata_cancel, task->cancel_gen) && dd_string_eq(g_edit.path, task->path))
	{
		g_edit.source_snapshot = task->snapshot;
		g_edit.has_source_snapshot = task->has_snapshot;
		memcpy(g_edit.source_digest, task->digest, sizeof g_edit.source_digest);
		g_edit.has_source_digest = task->has_digest;
		iw3_av_edit_plan_free(&g_edit.av_plan);
		iw3_av_edit_plan_free(&g_edit.av_mp4_plan);
		g_edit.av_plan = task->plan;
		g_edit.av_mp4_plan = task->mp4_plan;
		memset(&task->plan, 0, sizeof task->plan);
		memset(&task->mp4_plan, 0, sizeof task->mp4_plan);
		g_edit.inspecting_av = false;
		edit_update_panel_visibility();
		edit_set_status_for_media();
		if (ui_view_shown(&g_edit.block.view))
		{
			ui_update(&g_edit.block.view, ID_EDIT_SCRUBBER_CANVAS);
		}
		iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);
	}

	free_media_inspection(task);
}

static void edit_media_inspect_worker(void* block)
{
	iw3_media_inspect_task* task = block;

	if (iw3_snapshot_file(task->path, &task->snapshot) && task->snapshot.exists && !task->snapshot.directory)
	{
		task->has_snapshot = true;
		iw3_av_plan_edits(task->path, iw3_cs(""), &task->plan);
		iw3_av_plan_edits(task->path, iw3_cs(".mp4"), &task->mp4_plan);
		if (task->plan.readable && iw3_file_digest(task->path, &g_edit.metadata_cancel, task->cancel_gen, task->digest))
		{
			task->has_digest = iw3_matches_snapshot(task->path, &task->snapshot);
		}
	}

	if (iw3_ui_post_disposable(&media_inspect_ui_task, IW3_PAYLOAD(task)) != DD_OK)
	{
		free_media_inspection(task);
	}
}

static void edit_inspect_media(void)
{
	g_edit.metadata_cancel_gen = iw3_cancel_begin(&g_edit.metadata_cancel);
	g_edit.inspecting_av = true;
	g_edit.has_source_snapshot = false;
	g_edit.has_source_digest = false;
	iw3_av_edit_plan_free(&g_edit.av_plan);
	iw3_av_edit_plan_init(&g_edit.av_plan);
	iw3_av_edit_plan_free(&g_edit.av_mp4_plan);
	iw3_av_edit_plan_init(&g_edit.av_mp4_plan);

	iw3_media_inspect_task* task = (iw3_media_inspect_task*)dd_alloc(iw3_alloc(), sizeof *task);
	if (task == NULL)
	{
		g_edit.inspecting_av = false;
		return;
	}
	memset(task, 0, sizeof *task);
	task->path = g_edit.path;
	task->cancel_gen = g_edit.metadata_cancel_gen;
	iw3_av_edit_plan_init(&task->plan);
	iw3_av_edit_plan_init(&task->mp4_plan);

	if (iw3_async_post_owned(IW3_QUEUE_METADATA, edit_media_inspect_worker, task, free_media_inspection) != DD_OK)
	{
		g_edit.inspecting_av = false;
	}
}

static void edit_av_on_status(void* ctx, const iw3_playback_status* status)
{
	(void)ctx;
	if (!g_edit.is_av_mode || status == NULL)
	{
		return;
	}
	const iw3_playback_state prev = g_edit.playback.state;
	g_edit.playback = *status;

	if (g_edit.av_editing)
	{
		if (g_edit.scrubber_drag == 0 && status->state != IW3_PLAYBACK_ERROR && status->has_duration)
		{
			g_edit.media_position_ticks = status->position;
		}
		if (g_edit.scrubber_drag == 0 && g_edit.av_edits.end > 0.0 &&
		    (double)g_edit.media_position_ticks / (double)IW3_TICKS_PER_SECOND >= g_edit.av_edits.end &&
		    status->state == IW3_PLAYBACK_PLAYING && g_edit.player != NULL)
		{
			iw3_av_player_pause(g_edit.player);
		}
		if (prev != status->state)
		{
			if (status->state == IW3_PLAYBACK_ERROR && !g_edit.saving)
			{
				edit_set_status(iw3_cs(status->error));
			}
			iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);
		}
		if (ui_view_shown(&g_edit.block.view))
		{
			ui_update(&g_edit.block.view, ID_EDIT_SCRUBBER_CANVAS);
			ui_update(&g_edit.block.view, ID_EDIT_MEDIA_CANVAS);
		}
		return;
	}

	if (ui_view_shown(&g_edit.block.view))
	{
		ui_enable(&g_edit.block.view, ID_EDIT_MEDIA_PLAY_BTN, iw3_av_can_play(status->state));
		ui_enable(&g_edit.block.view, ID_EDIT_MEDIA_PAUSE_BTN, status->state == IW3_PLAYBACK_PLAYING);
		ui_enable(&g_edit.block.view, ID_EDIT_MEDIA_STOP_BTN,
		          status->state == IW3_PLAYBACK_PLAYING || status->state == IW3_PLAYBACK_PAUSED ||
		              status->state == IW3_PLAYBACK_OPENING);
		ui_enable(&g_edit.block.view, ID_EDIT_MEDIA_SEEK_SLIDER,
		          status->can_seek && status->has_duration && status->duration > 0);
		if (status->duration > 0)
		{
			const double frac = clamp_f64((double)status->position / (double)status->duration, 0.0, 1.0);
			g_edit.block.media_seek_slider.value = frac * 1000.0;
			ui_update(&g_edit.block.view, ID_EDIT_MEDIA_SEEK_SLIDER);
		}
		char pbuf[48], dbuf[48];
		const dd_string pstr = iw3_format_trim_time((double)status->position / (double)IW3_TICKS_PER_SECOND,
		                                            dd_slice_of(pbuf, sizeof pbuf));
		const dd_string dstr = status->has_duration
		                           ? iw3_format_trim_time((double)status->duration / (double)IW3_TICKS_PER_SECOND,
		                                                  dd_slice_of(dbuf, sizeof dbuf))
		                           : iw3_cs("unknown");
		snprintf(g_edit.block.media_seek_buf, sizeof g_edit.block.media_seek_buf, "Position: %.*s / %.*s",
		         (int)pstr.len, (const char*)pstr.p, (int)dstr.len, (const char*)dstr.p);
		ui_update(&g_edit.block.view, ID_EDIT_MEDIA_SEEK_LABEL);
	}
	edit_set_status_for_media();
}

static void edit_av_on_picture(void* ctx, const iw3_image* picture, uint32_t generation)
{
	(void)ctx;
	if (!g_edit.is_av_mode || picture == NULL)
	{
		return;
	}
	if (generation != g_edit.video_frame_gen && iw3_items_put_video_frame(&g_edit.video_texture, picture) == DD_OK)
	{
		g_edit.video_frame_gen = generation;
	}
	if (ui_view_shown(&g_edit.block.view))
	{
		ui_update(&g_edit.block.view, ID_EDIT_MEDIA_CANVAS);
	}
}

static void edit_av_invalidate_host(void* ctx, uint32_t invalid)
{
	(void)ctx;
	iw3_frame_invalidate_view(invalid);
}

static dd_status edit_av_queue_ui_host(void* ctx, const iw3_disposable_task* task, dd_view_u8 payload)
{
	(void)ctx;
	return iw3_ui_post_disposable(task, payload);
}

static void edit_start_playback(void)
{
	if (g_edit.player != NULL || g_edit.path.len == 0)
	{
		return;
	}
	const iw3_av_host host = {edit_av_invalidate_host, edit_av_queue_ui_host, NULL};
	g_edit.player = iw3_av_player_create(host, edit_av_on_status, NULL);
	if (g_edit.player != NULL)
	{
		iw3_av_player_set_picture_handler(g_edit.player, edit_av_on_picture, NULL);
		const iw3_av_open_options opt = iw3_av_open_options_default(!g_edit.av_editing);
		iw3_av_player_volume(g_edit.player, g_edit.av_edits.remove_audio
		                                        ? 0.0f
		                                        : (float)g_edit.block.media_volume_slider.value / 100.0f);
		iw3_av_player_open(g_edit.player, g_edit.path, &opt);
		iw3_av_player_turn(g_edit.player, g_edit.av_edits.quarter_turns);
	}
}

/* ---- Media Draft & Undo -------------------------------------------------------------------------------------- */

static iw3_av_draft_snapshot edit_av_snapshot(void)
{
	return (iw3_av_draft_snapshot){g_edit.av_edits.start, g_edit.av_edits.end, g_edit.av_edits.remove_audio,
	                               g_edit.av_edits.quarter_turns};
}

static void edit_push_av_undo(iw3_av_draft_snapshot before)
{
	if (av_draft_eq(before, edit_av_snapshot()))
	{
		return;
	}
	if (g_edit.av_undo_count >= IW3_EDIT_AV_MAX_UNDO)
	{
		memmove(&g_edit.av_undo[0], &g_edit.av_undo[1], (IW3_EDIT_AV_MAX_UNDO - 1) * sizeof(iw3_av_draft_snapshot));
		g_edit.av_undo_count = IW3_EDIT_AV_MAX_UNDO - 1;
	}
	g_edit.av_undo[g_edit.av_undo_count++] = before;
}

static void edit_apply_av_draft(iw3_av_draft_snapshot next, bool record_undo)
{
	const iw3_av_draft_snapshot prev = edit_av_snapshot();
	g_edit.av_edits.start = next.trim_start;
	g_edit.av_edits.end = next.trim_end;
	g_edit.av_edits.remove_audio = next.remove_sound;
	g_edit.av_edits.quarter_turns = next.quarter_turns;
	if (!av_draft_eq(prev, next))
	{
		++g_edit.av_revision;
		if (record_undo)
		{
			edit_push_av_undo(prev);
		}
	}
	if (g_edit.player != NULL)
	{
		if (prev.quarter_turns != next.quarter_turns)
		{
			iw3_av_player_turn(g_edit.player, next.quarter_turns);
		}
		if (prev.remove_sound != next.remove_sound)
		{
			const float vol = next.remove_sound ? 0.0f : (float)g_edit.block.media_volume_slider.value / 100.0f;
			iw3_av_player_volume(g_edit.player, vol);
		}
	}
	edit_populate_controls();
	edit_set_status_for_media();
	if (ui_view_shown(&g_edit.block.view))
	{
		ui_update(&g_edit.block.view, ID_EDIT_SCRUBBER_CANVAS);
	}
	iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);
}

void iw3_edit_view_trim_drag(bool active)
{
	if (!iw3_edit_view_edits_av())
	{
		return;
	}
	if (active)
	{
		g_edit.av_before_drag = edit_av_snapshot();
		return;
	}
	edit_push_av_undo(g_edit.av_before_drag);
}

void iw3_edit_view_trim(double start, double end)
{
	if (!iw3_edit_view_edits_av())
	{
		return;
	}
	iw3_av_draft_snapshot next = edit_av_snapshot();
	next.trim_start = fmax(0.0, start);
	next.trim_end = fmax(0.0, end);
	edit_apply_av_draft(next, g_edit.scrubber_drag == 0);
}

void iw3_edit_view_trim_start_here(void)
{
	if (!iw3_edit_view_edits_av() || g_edit.av_plan.duration <= 0.0)
	{
		return;
	}
	const double pos = (double)g_edit.media_position_ticks / (double)IW3_TICKS_PER_SECOND;
	const double end = g_edit.av_edits.end > 0.0 ? g_edit.av_edits.end : g_edit.av_plan.duration;
	iw3_edit_view_trim(clamp_f64(pos, 0.0, fmax(0.0, end - 0.01)), g_edit.av_edits.end);
}

void iw3_edit_view_trim_end_here(void)
{
	if (!iw3_edit_view_edits_av() || g_edit.av_plan.duration <= 0.0)
	{
		return;
	}
	const double pos = (double)g_edit.media_position_ticks / (double)IW3_TICKS_PER_SECOND;
	const double end = clamp_f64(pos, g_edit.av_edits.start + 0.01, g_edit.av_plan.duration);
	iw3_edit_view_trim(g_edit.av_edits.start, end >= g_edit.av_plan.duration - 0.05 ? 0.0 : end);
}

void iw3_edit_view_trim_clear(void)
{
	if (!iw3_edit_view_edits_av())
	{
		return;
	}
	iw3_edit_view_trim(0.0, 0.0);
}

void iw3_edit_view_toggle_play(void)
{
	if (g_edit.player == NULL || g_edit.saving)
	{
		return;
	}
	if (g_edit.playback.state == IW3_PLAYBACK_PLAYING)
	{
		iw3_av_player_pause(g_edit.player);
	}
	else
	{
		if (g_edit.av_editing)
		{
			const double pos = (double)g_edit.media_position_ticks / (double)IW3_TICKS_PER_SECOND;
			if (pos < g_edit.av_edits.start || (g_edit.av_edits.end > 0.0 && pos >= g_edit.av_edits.end))
			{
				const int64_t t = (int64_t)llround(g_edit.av_edits.start * (double)IW3_TICKS_PER_SECOND);
				g_edit.media_position_ticks = t;
				iw3_av_player_seek(g_edit.player, t, false);
			}
		}
		iw3_av_player_play(g_edit.player);
	}
}

void iw3_edit_view_toggle_mute(void)
{
	if (!iw3_edit_view_can_mute())
	{
		return;
	}
	const int32_t v = g_edit.block.media_volume_slider.value > 0.0 ? 0 : g_edit.unmuted_volume;
	g_edit.block.media_volume_slider.value = (double)v;
	iw3_av_player_volume(g_edit.player, g_edit.av_edits.remove_audio ? 0.0f : (float)v / 100.0f);
	if (ui_view_shown(&g_edit.block.view))
	{
		ui_update(&g_edit.block.view, ID_EDIT_MEDIA_VOLUME_SLIDER);
	}
	iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);
}

/* ---- Save / Save As Flows ------------------------------------------------------------------------------------ */

typedef struct iw3_edit_save_task
{
	iw3_ui_parcel completion;
	iw3_photo_edit_version photo_version;
	uint64_t save_id;
	uint64_t av_revision;
	uint64_t av_view;
	uint32_t av_inspection;
	bool delivery_refused;
	bool is_av;
	bool in_place;
	char src_path[IW3_PATH_CAP];
	char dst_path[IW3_PATH_CAP];
	iw3_edit_save_action next_action;
	iw3_file_snapshot src_snapshot;
	iw3_file_snapshot dst_snapshot;
	uint8_t src_digest[32];
	iw3_image_edits photo_edits;
	iw3_av_edits av_edits;
	iw3_image_save_format save_format;
	iw3_file_encode_params encode_params;
	iw3_av_remux_result av_result;
	bool success;
	char error[IW3_MESSAGE_CAP];
	char warning[IW3_LINE_CAP];
	uint32_t cancel_gen;
} iw3_edit_save_task;

static void free_edit_save(void* block)
{
	dd_free(iw3_alloc(), block, sizeof(iw3_edit_save_task));
}

static void edit_finish_action(iw3_edit_save_action action, dd_string saved_path)
{
	iw3_view_state* vs = edit_vs();
	switch (action)
	{
	case IW3_EDIT_SAVE_NONE: break;
	case IW3_EDIT_SAVE_CURRENT:
		if (g_edit.is_av_mode)
		{
			edit_inspect_media();
			edit_start_playback();
		}
		else
		{
			edit_load_photo();
		}
		break;
	case IW3_EDIT_SAVE_AS:
		if (g_edit.is_av_mode)
		{
			iw3_edit_view_open_media(saved_path, g_edit.av_editing);
		}
		else
		{
			const dd_string s = iw3_intern(saved_path);
			iw3_array_clear(&g_edit.targets);
			dd_string* slot = (dd_string*)iw3_array_push(&g_edit.targets);
			if (slot != NULL)
			{
				*slot = s;
			}
			edit_clear_strip();
			iw3_edit_view_set_photo(s);
		}
		break;
	case IW3_EDIT_SAVE_NEXT:
	case IW3_EDIT_SAVE_PREV:
		if (g_edit.targets.count > 1)
		{
			const size_t next = (action == IW3_EDIT_SAVE_NEXT)
			                        ? (g_edit.index + 1) % g_edit.targets.count
			                        : (g_edit.index + g_edit.targets.count - 1) % g_edit.targets.count;
			const dd_string* p = (const dd_string*)iw3_array_at(&g_edit.targets, next);
			iw3_edit_view_set_photo(*p);
		}
		break;
	case IW3_EDIT_SAVE_CLOSE: (void)iw3_frame_close_task(); break;
	case IW3_EDIT_SAVE_EXIT:
		iw3_image_edits_init(&g_edit.edits);
		memset(&g_edit.av_edits, 0, sizeof g_edit.av_edits);
		iw3_view_state_set_view_mode(vs, IW3_VIEW_TYPE_ITEMS);
		(void)iw3_frame_close_task();
		break;
	case IW3_EDIT_SAVE_SELECT_ITEM:
		if (g_edit.has_pending_select_item)
		{
			g_edit.has_pending_select_item = false;
			iw3_edit_view_set_photo(g_edit.pending_select_item.path);
		}
		break;
	}
}

static void edit_apply_save_result(iw3_edit_save_task* task)
{
	if (task->save_id != g_edit.save_id)
	{
		free_edit_save(task);
		return;
	}
	g_edit.save_id = 0;
	g_edit.saving = false;
	iw3_dialog_status_close();
	edit_populate_controls();
	iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);

	if (task->warning[0] != 0)
	{
		iw3_diagnostics_write(iw3_cs(task->warning));
	}

	if (task->is_av)
	{
		const bool current = g_edit.is_av_mode && g_edit.av_editing && task->av_view == g_edit.block.view.generation &&
		                     !iw3_cancelled(&g_edit.metadata_cancel, task->av_inspection) &&
		                     dd_string_eq(g_edit.path, iw3_cs(task->src_path));
		if (!current || task->av_revision != g_edit.av_revision || task->delivery_refused)
		{
			if (current)
			{
				edit_start_playback();
				edit_set_status(iw3_cs(task->success ? "Media saved. The current draft has been kept."
				                                     : "Nothing was saved. The current draft has been kept."));
			}
			free_edit_save(task);
			return;
		}
	}
	if (!task->is_av && (!edit_photo_version_current(task->photo_version) ||
	                     !iw3_image_edits_eq(&task->photo_edits, &g_edit.edits) || task->delivery_refused))
	{
		if (iw3_frame_active_view() == IW3_VIEW_TYPE_EDIT && !g_edit.is_av_mode)
		{
			edit_set_status_for_photo();
			if (task->delivery_refused)
			{
				edit_set_status(iw3_cs(task->success ? "Photo saved, but Edit stayed open. The draft has been kept."
				                                     : "Could not save. The draft has been kept."));
			}
		}
		free_edit_save(task);
		return;
	}

	if (!task->success)
	{
		if (task->is_av && task->av_result.status == IW3_AV_REMUX_CANCELLED)
		{
			edit_set_status_for_media();
			if (g_edit.player == NULL)
			{
				edit_start_playback();
			}
		}
		else
		{
			const char* msg = task->error[0] != 0 ? task->error : "Could not save. The draft has been kept.";
			iw3_dialog_message(IW3_ICON_ERROR, iw3_cs("Edit"), iw3_cs(msg), NULL, NULL);
			if (task->is_av)
			{
				edit_set_status_for_media();
				if (g_edit.player == NULL)
				{
					edit_start_playback();
				}
			}
			else
			{
				edit_set_status_for_photo();
			}
		}
		dd_free(iw3_alloc(), task, sizeof *task);
		return;
	}

	if (task->is_av && (task->av_result.repairs.skipped > 0 || task->av_result.repairs.ended_at >= 0.0))
	{
		char rbuf[IW3_MESSAGE_CAP];
		const dd_string rmsg = iw3_edit_repair_report(task->av_result.repairs.skipped, task->av_result.repairs.ended_at,
		                                              dd_slice_of(rbuf, sizeof rbuf));
		iw3_dialog_message(IW3_ICON_REPAIR, iw3_cs("Edit media"), rmsg, NULL, NULL);
	}

	if (task->is_av)
	{
		memset(&g_edit.av_edits, 0, sizeof g_edit.av_edits);
		g_edit.av_undo_count = 0;
	}
	else
	{
		iw3_image_edits_init(&g_edit.edits);
		iw3_edit_history_clear(&g_edit.history);
	}
	edit_persist_options();
	edit_finish_action(task->next_action, iw3_cs(task->dst_path));
	dd_free(iw3_alloc(), task, sizeof *task);
}

static void discard_save(dd_view_u8 payload)
{
	discard_task_block(payload, free_edit_save);
}

static void edit_save_ui(dd_view_u8 payload);
static const iw3_disposable_task edit_save_ui_task = {edit_save_ui, discard_save};

static void edit_save_ui(dd_view_u8 payload)
{
	if (payload.len == sizeof(iw3_edit_save_task*))
	{
		iw3_edit_save_task* task = NULL;
		memcpy(&task, payload.p, sizeof task);
		edit_apply_save_result(task);
	}
}

static void edit_save_ui_after_refusal(iw3_ui_parcel* parcel)
{
	iw3_edit_save_task* task = (iw3_edit_save_task*)parcel;
	edit_apply_save_result(task);
}

static bool edit_prepare_photo_output(iw3_image** image, iw3_image_save_format format, const iw3_picture_signal* signal)
{
	if (image == NULL || *image == NULL || (format != IW3_SAVE_JPEG && format != IW3_SAVE_WEBP) ||
	    !draw_pixel_is_wide((*image)->pixels.format))
	{
		return image != NULL && *image != NULL;
	}

	const dd_image_view source = iw3_image_view(*image);
	const dd_pixel_format output_format = draw_pixel_has_alpha(source.format) ? DD_PIXEL_BGRA8 : DD_PIXEL_BGRX8;
	iw3_image* output = iw3_image_create(output_format, source.width, source.height);
	if (output == NULL)
	{
		return false;
	}
	output->orientation = (*image)->orientation;
	output->limited_range = (*image)->limited_range;
	output->timestamp = (*image)->timestamp;

	bool ok = false;
	if (signal != NULL && signal->has_hdr)
	{
		dd_arena scratch;
		dd_arena_init_growable(&scratch, iw3_alloc(), 0);
		dd_error error;
		memset(&error, 0, sizeof error);
		ok = lf_map_hdr_to_sdr(&source, &signal->hdr, &scratch, output->pixels, &error) == DD_OK;
		dd_arena_free(&scratch);
	}
	else
	{
		ok = draw_surface_to_8_bit(source, output->pixels) == DD_OK;
	}
	if (!ok)
	{
		iw3_image_release(output);
		return false;
	}
	iw3_image_release(*image);
	*image = output;
	return true;
}

static void edit_run_photo_save(iw3_edit_save_task* task)
{
	const dd_string src = iw3_cs(task->src_path);
	const dd_string dst = iw3_cs(task->dst_path);

	if (!iw3_matches_snapshot(src, &task->src_snapshot) || !iw3_matches_snapshot(dst, &task->dst_snapshot))
	{
		iw3_text_copy(dd_slice_of(task->error, sizeof task->error),
		              iw3_cs("The file changed while saving. Nothing was saved; the draft has been kept."));
		return;
	}
	if (task->in_place &&
	    iw3_in_place_edit_block_reason(src, task->save_format, dd_slice_of(task->error, sizeof task->error)).len != 0)
	{
		return;
	}
	iw3_picture_signal signal;
	iw3_picture_signal_init(&signal);
	const iw3_image* full = iw3_load_image_for_edit(src, &signal);
	if (!edit_valid_image(full) || signal.narrowed || signal.tone_mapped)
	{
		iw3_text_copy(dd_slice_of(task->error, sizeof task->error),
		              iw3_cs("The full-resolution photo could not be decoded. Nothing was saved."));
		iw3_image_release(full);
		iw3_picture_signal_free(&signal);
		return;
	}
	iw3_array profile;
	iw3_array_init(&profile, 1);
	const dd_status profile_status = iw3_read_colour_profile_bytes(src, &profile);
	iw3_image* rendered = profile_status == DD_OK ? iw3_apply_image_edits(full, &task->photo_edits, true,
	                                                                      signal.has_hdr ? &signal.hdr : NULL,
	                                                                      dd_view_u8_make(profile.p, profile.count))
	                                              : NULL;
	iw3_array_free(&profile);
	if (!edit_valid_image(rendered))
	{
		iw3_text_copy(dd_slice_of(task->error, sizeof task->error),
		              profile_status == DD_OK
		                  ? iw3_cs("These edits leave no usable image. Adjust or reset the geometry.")
		                  : iw3_cs("The source colour profile could not be read. Nothing was saved."));
		iw3_image_release(full);
		iw3_picture_signal_free(&signal);
		return;
	}
	task->encode_params.has_hdr = signal.has_hdr;
	task->encode_params.hdr = signal.hdr;
	if (!edit_prepare_photo_output(&rendered, task->save_format, &signal))
	{
		iw3_text_copy(
			dd_slice_of(task->error, sizeof task->error),
			iw3_cs("The edited HDR or high-depth photo could not be prepared in this format. Nothing was saved."));
		iw3_image_release(rendered);
		iw3_image_release(full);
		iw3_picture_signal_free(&signal);
		return;
	}
	if (draw_pixel_is_packed(rendered->pixels.format))
	{
		task->encode_params.has_hdr = false;
	}
	iw3_undo_history* undo_hist = iw3_undo_history_instance();
	iw3_undo_batch* journal = undo_hist != NULL ? iw3_undo_history_begin(undo_hist, iw3_cs("Photo Edit")) : NULL;
	const dd_string targets[1] = {dst};
	char err_buf[IW3_LINE_CAP];
	err_buf[0] = 0;
	if (undo_hist == NULL || (journal != NULL && iw3_undo_batch_protect(journal, (dd_view_string){targets, 1},
	                                                                    dd_slice_of(err_buf, sizeof err_buf))))
	{
		uint8_t digest[32];
		if (task->in_place && (!iw3_file_digest(src, NULL, 0, digest) || memcmp(digest, task->src_digest, 32) != 0))
		{
			iw3_text_copy(dd_slice_of(task->error, sizeof task->error),
			              iw3_cs("The original contents changed. Nothing was saved; the draft has been kept."));
		}
		else
		{
			char orig_loc[IW3_PATH_CAP];
			orig_loc[0] = 0;
			if (iw3_save_image(rendered, dst, task->save_format, &task->encode_params, task->in_place, NULL, NULL,
			                   &task->dst_snapshot, dd_slice_of(orig_loc, sizeof orig_loc)))
			{
				task->success = true;
				if (journal != NULL)
				{
					iw3_undo_batch_completed(journal, (dd_view_string){targets, 1},
					                         dd_slice_of(task->warning, sizeof task->warning));
				}
			}
			else
			{
				iw3_text_copy(dd_slice_of(task->error, sizeof task->error), iw3_cs("Could not save the edited photo."));
			}
		}
	}
	else if (err_buf[0] != 0)
	{
		iw3_text_copy(dd_slice_of(task->error, sizeof task->error), iw3_cs(err_buf));
	}
	else
	{
		iw3_text_copy(dd_slice_of(task->error, sizeof task->error), iw3_cs("Undo protection failed."));
	}
	if (journal != NULL)
	{
		iw3_undo_batch_finish(journal, dd_slice_of(task->warning, sizeof task->warning));
		iw3_undo_batch_release(journal);
	}
	iw3_image_release(rendered);
	iw3_image_release(full);
	iw3_picture_signal_free(&signal);
}

static void edit_save_worker(void* block)
{
	iw3_edit_save_task* task = block;

	const dd_string src = iw3_cs(task->src_path);
	const dd_string dst = iw3_cs(task->dst_path);

	if (task->is_av)
	{
		if (iw3_cancelled(&g_edit.save_cancel, task->cancel_gen))
		{
			task->av_result.status = IW3_AV_REMUX_CANCELLED;
		}
		else if (!iw3_matches_snapshot(src, &task->src_snapshot))
		{
			iw3_text_copy(dd_slice_of(task->error, sizeof task->error),
			              iw3_cs("The input changed or the operation was cancelled. Nothing was saved."));
		}
		else
		{
			iw3_undo_history* undo_hist = iw3_undo_history_instance();
			iw3_undo_batch* journal = undo_hist != NULL ? iw3_undo_history_begin(undo_hist, iw3_cs("Media Edit"))
			                                            : NULL;
			const dd_string targets[1] = {dst};
			char err_buf[IW3_LINE_CAP];
			err_buf[0] = 0;
			if ((task->in_place || undo_hist != NULL) &&
			    (journal == NULL ||
			     !iw3_undo_batch_protect(journal, (dd_view_string){targets, 1}, dd_slice_of(err_buf, sizeof err_buf))))
			{
				iw3_text_copy(dd_slice_of(task->error, sizeof task->error),
				              err_buf[0] != 0 ? iw3_cs(err_buf) : iw3_cs("Undo protection failed."));
			}
			else
			{
				char staged[IW3_PATH_CAP];
				task->av_result = iw3_av_remux_stage(src, dst, dd_slice_of(staged, sizeof staged), &task->av_edits,
				                                     &g_edit.save_cancel, task->cancel_gen);
				if (task->av_result.status == IW3_AV_REMUX_DONE)
				{
					uint8_t digest[32];
					if (iw3_cancelled(&g_edit.save_cancel, task->cancel_gen) ||
					    !iw3_matches_snapshot(src, &task->src_snapshot) ||
					    !iw3_file_digest(src, &g_edit.save_cancel, task->cancel_gen, digest) ||
					    memcmp(digest, task->src_digest, 32) != 0 ||
					    (journal != NULL && !iw3_undo_batch_validate_before(journal, (dd_view_string){targets, 1},
					                                                        dd_slice_of(err_buf, sizeof err_buf))) ||
					    iw3_cancelled(&g_edit.save_cancel, task->cancel_gen))
					{
						sys_path_delete(iw3_cs(staged), NULL);
						if (iw3_cancelled(&g_edit.save_cancel, task->cancel_gen))
						{
							task->av_result.status = IW3_AV_REMUX_CANCELLED;
						}
						iw3_text_copy(dd_slice_of(task->error, sizeof task->error),
						              err_buf[0] != 0 ? iw3_cs(err_buf)
						                              : iw3_cs("The input changed or the operation was cancelled."));
					}
					else
					{
						dd_status pub_st = task->in_place ? sys_path_replace(iw3_cs(staged), dst, NULL)
						                                  : sys_path_rename(iw3_cs(staged), dst, NULL);
						if (pub_st == DD_OK)
						{
							task->success = true;
							if (journal != NULL)
							{
								iw3_undo_batch_completed(journal, (dd_view_string){targets, 1},
								                         dd_slice_of(task->warning, sizeof task->warning));
							}
						}
						else
						{
							sys_path_delete(iw3_cs(staged), NULL);
							iw3_text_copy(dd_slice_of(task->error, sizeof task->error),
							              iw3_cs("Could not publish the copy. No file was replaced."));
						}
					}
				}
				else
				{
					iw3_text_copy(dd_slice_of(task->error, sizeof task->error), iw3_cs(task->av_result.error));
				}
			}
			if (journal != NULL)
			{
				iw3_undo_batch_finish(journal, dd_slice_of(task->warning, sizeof task->warning));
				iw3_undo_batch_release(journal);
			}
		}
	}
	else
	{
		edit_run_photo_save(task);
	}

	if (iw3_ui_post_disposable(&edit_save_ui_task, IW3_PAYLOAD(task)) != DD_OK)
	{
		task->delivery_refused = true;
		iw3_ui_post_parcel(&task->completion, edit_save_ui_after_refusal);
	}
}

static void edit_on_cancel_save_dialog(void* ctx, uint32_t button)
{
	(void)ctx;
	(void)button;
	iw3_edit_view_cancel_save();
}

static bool edit_init_photo_save_task(iw3_edit_save_task* task, dd_string dst, bool in_place,
                                      iw3_edit_save_action next_action, dd_string* out_err)
{
	if (g_edit.loading || g_edit.saving || !edit_valid_image(g_edit.source))
	{
		*out_err = iw3_cs("The full photo is not available yet. The draft has been kept.");
		return false;
	}
	if (in_place && !iw3_path_equal(g_edit.path, dst))
	{
		*out_err = iw3_cs("An in-place save must keep the original filename.");
		return false;
	}
	iw3_image_save_format save_fmt = IW3_SAVE_JPEG;
	if (!edit_save_format_for_ext(sys_path_extension(dst), &save_fmt))
	{
		*out_err = iw3_cs("Choose an image filename supported by an available encoder.");
		return false;
	}
	iw3_file_snapshot dst_snap;
	if (!iw3_snapshot_file(dst, &dst_snap))
	{
		*out_err = iw3_cs("The destination could not be checked. Nothing was saved.");
		return false;
	}
	if (!in_place && dst_snap.exists)
	{
		*out_err = iw3_cs("Save as does not replace existing files. Choose a new filename.");
		return false;
	}
	if (in_place && (!dst_snap.exists || dst_snap.directory || dst_snap.read_only || dst_snap.reparse))
	{
		*out_err = iw3_cs("The original is unavailable, read-only or a link. Use Save as to keep it unchanged.");
		return false;
	}
	if (!g_edit.has_source_snapshot || !iw3_matches_snapshot(g_edit.path, &g_edit.source_snapshot) ||
	    (in_place && !g_edit.has_source_digest))
	{
		*out_err = iw3_cs(
			"The source photo changed or could not be verified. Nothing was saved; the draft has been kept.");
		return false;
	}

	memset(task, 0, sizeof *task);
	task->is_av = false;
	task->in_place = in_place;
	iw3_text_copy(dd_slice_of(task->src_path, sizeof task->src_path), g_edit.path);
	iw3_text_copy(dd_slice_of(task->dst_path, sizeof task->dst_path), dst);
	task->next_action = next_action;
	task->src_snapshot = g_edit.source_snapshot;
	task->dst_snapshot = dst_snap;
	memcpy(task->src_digest, g_edit.source_digest, 32);
	task->photo_edits = g_edit.edits;
	task->save_format = save_fmt;
	task->encode_params = iw3_file_encode_params_default();
	task->encode_params.bit_depth = g_edit.source_bit_depth >= 12 ? 12 : 10;
	task->encode_params.carry = IW3_CARRY_ALL;
	task->encode_params.metadata_source = iw3_cs(task->src_path);
	switch (save_fmt)
	{
	case IW3_SAVE_JPEG: task->encode_params.quality = g_edit.jpeg_quality; break;
	case IW3_SAVE_WEBP:
		task->encode_params.quality = g_edit.webp_quality;
		task->encode_params.lossless = g_edit.webp_lossless;
		break;
	case IW3_SAVE_JXL:
		task->encode_params.quality = g_edit.jxl_quality;
		task->encode_params.lossless = g_edit.jxl_lossless;
		break;
	case IW3_SAVE_AVIF:
		task->encode_params.quality = g_edit.avif_quality;
		task->encode_params.lossless = g_edit.avif_lossless;
		break;
	case IW3_SAVE_PNG:
	case IW3_SAVE_BMP:
	case IW3_SAVE_TIFF: break;
	}
	return true;
}

static bool edit_start_photo_save(dd_string dst, bool in_place, iw3_edit_save_action next_action)
{
	iw3_edit_save_task* task = (iw3_edit_save_task*)dd_alloc(iw3_alloc(), sizeof *task);
	if (task == NULL)
	{
		edit_set_status(iw3_cs("Could not start the save. The draft has been kept."));
		return false;
	}
	dd_string err = iw3_string_empty();
	if (!edit_init_photo_save_task(task, dst, in_place, next_action, &err))
	{
		dd_free(iw3_alloc(), task, sizeof *task);
		iw3_dialog_message(IW3_ICON_ERROR, iw3_cs("Edit"), err, NULL, NULL);
		return false;
	}

	task->photo_version = edit_photo_version();
	task->save_id = ++s_edit_request_id;
	g_edit.save_id = task->save_id;
	g_edit.saving = true;
	edit_populate_controls();
	char st_buf[IW3_LINE_CAP];
	const dd_string fname = sys_path_file_name(dst);
	snprintf(st_buf, sizeof st_buf, "Saving %.*s...", (int)fname.len, (const char*)fname.p);
	edit_set_status(iw3_cs(st_buf));
	iw3_dialog_status_show(IW3_ICON_SAVE, iw3_cs(st_buf), false, NULL, NULL);

	if (iw3_async_post_owned(IW3_QUEUE_TASK, edit_save_worker, task, free_edit_save) != DD_OK)
	{
		g_edit.save_id = 0;
		g_edit.saving = false;
		iw3_dialog_status_close();
		edit_populate_controls();
		edit_set_status(iw3_cs("Could not start the save. The draft has been kept."));
		iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);
		return false;
	}
	return true;
}

static bool edit_start_media_save(dd_string dst, bool in_place, iw3_edit_save_action next_action)
{
	if (g_edit.saving || !iw3_edit_view_edits_av() || !g_edit.has_source_snapshot || !g_edit.has_source_digest)
	{
		return false;
	}
	if (in_place && iw3_undo_history_instance() == NULL)
	{
		iw3_dialog_message(
			IW3_ICON_ERROR, iw3_cs("Edit media"),
			iw3_cs("Session Undo is unavailable. The original was not replaced. Use Save As to save a copy."), NULL,
			NULL);
		return false;
	}
	iw3_file_snapshot dst_snap;
	if (!iw3_snapshot_file(dst, &dst_snap) ||
	    (in_place ? (dst_snap.read_only || dst_snap.reparse || !dst_snap.exists) : dst_snap.exists))
	{
		iw3_dialog_message(IW3_ICON_ERROR, iw3_cs("Edit media"),
		                   iw3_cs(in_place ? "The original changed or is read-only. Nothing was saved."
		                                   : "Save As needs a new, available name. Nothing was saved."),
		                   NULL, NULL);
		return false;
	}
	iw3_edit_save_task* task = (iw3_edit_save_task*)dd_alloc(iw3_alloc(), sizeof *task);
	if (task == NULL)
	{
		edit_set_status(iw3_cs("Not enough memory to save. The draft has been kept."));
		return false;
	}
	memset(task, 0, sizeof *task);
	task->is_av = true;
	task->save_id = ++s_edit_request_id;
	g_edit.save_id = task->save_id;
	task->av_revision = g_edit.av_revision;
	task->av_view = g_edit.block.view.generation;
	task->av_inspection = g_edit.metadata_cancel_gen;
	task->in_place = in_place;
	iw3_text_copy(dd_slice_of(task->src_path, sizeof task->src_path), g_edit.path);
	iw3_text_copy(dd_slice_of(task->dst_path, sizeof task->dst_path), dst);
	task->next_action = next_action;
	task->src_snapshot = g_edit.source_snapshot;
	task->dst_snapshot = dst_snap;
	memcpy(task->src_digest, g_edit.source_digest, 32);
	task->av_edits = g_edit.av_edits;
	task->av_edits.index_first = g_edit.media_index_first;
	task->av_edits.repair = g_edit.media_repair;
	task->cancel_gen = iw3_cancel_begin(&g_edit.save_cancel);
	g_edit.save_cancel_gen = task->cancel_gen;
	task->av_result.repairs.ended_at = -1.0;

	iw3_av_player_destroy(g_edit.player);
	g_edit.player = NULL;
	edit_release_tex(&g_edit.video_texture);
	g_edit.video_frame_gen = 0;
	g_edit.saving = true;
	edit_populate_controls();
	char st_buf[IW3_LINE_CAP];
	const dd_string fname = sys_path_file_name(dst);
	snprintf(st_buf, sizeof st_buf, "Copying media to %.*s...", (int)fname.len, (const char*)fname.p);
	edit_set_status(iw3_cs(st_buf));
	iw3_dialog_status_show(IW3_ICON_SAVE, iw3_cs(st_buf), true, edit_on_cancel_save_dialog, NULL);

	if (iw3_async_post_owned(IW3_QUEUE_TASK, edit_save_worker, task, free_edit_save) != DD_OK)
	{
		g_edit.save_id = 0;
		g_edit.saving = false;
		iw3_dialog_status_close();
		edit_populate_controls();
		edit_start_playback();
		edit_set_status(iw3_cs("Could not start saving. The draft has been kept."));
		return false;
	}
	return true;
}

static bool edit_path_exists(void* ctx, dd_string path)
{
	(void)ctx;
	sys_file_info info;
	return sys_path_info(path, &info, NULL) == DD_OK;
}

static iw3_edit_test_save_picker_fn* s_edit_test_save_picker;
static void* s_edit_test_save_picker_ctx;

void iw3_edit_view_set_save_picker_for_tests(iw3_edit_test_save_picker_fn* fn, void* ctx)
{
	s_edit_test_save_picker = fn;
	s_edit_test_save_picker_ctx = ctx;
}

bool iw3_edit_view_save_action_pending_for_tests(void)
{
	return g_edit.pending_action != IW3_EDIT_SAVE_NONE;
}

static void edit_show_save_dialog(const pf_file_dialog* dlg)
{
	const dd_status status = s_edit_test_save_picker != NULL ? s_edit_test_save_picker(s_edit_test_save_picker_ctx, dlg)
	                                                         : pf_file_dialog_show(dlg);
	if (status != DD_OK)
	{
		g_edit.picker_token = 0;
		g_edit.pending_action = IW3_EDIT_SAVE_NONE;
		edit_set_status(iw3_cs("The Save as dialog could not be shown. Nothing was saved."));
	}
}

static void edit_start_save_as_dialog(iw3_edit_save_action after_select, dd_string suggested)
{
	g_edit.pending_action = after_select;
	pf_file_dialog dlg;
	memset(&dlg, 0, sizeof dlg);
	dlg.kind = PF_DIALOG_SAVE;
	dlg.window = IW3_WINDOW_MAIN;
	dlg.view = &g_edit.block.view;
	g_edit.picker_token = ++s_edit_request_id;
	dlg.token = g_edit.picker_token;
	dlg.generation = g_edit.block.view.generation;
	dlg.folder = sys_path_folder(suggested);
	dlg.name = sys_path_file_name(suggested);

	if (g_edit.is_av_mode)
	{
		pf_file_filter av_filters[2];
		char pat_bufs[2][128];
		const size_t n = iw3_edit_save_filters(g_edit.path, g_edit.av_mp4_plan.can_edit, av_filters, pat_bufs);
		if (n == 0)
		{
			g_edit.picker_token = 0;
			g_edit.pending_action = IW3_EDIT_SAVE_NONE;
			return;
		}
		dlg.filters.p = av_filters;
		dlg.filters.len = n;
		edit_show_save_dialog(&dlg);
		return;
	}

	pf_file_filter pic_filters[5];
	dlg.filters = edit_picture_save_filters(pic_filters);
	edit_show_save_dialog(&dlg);
}

static void edit_on_fallback_confirm(void* ctx, uint32_t button)
{
	(void)ctx;
	if (button != IW3_DIALOG_OK || !edit_pending_action_current())
	{
		g_edit.pending_action = IW3_EDIT_SAVE_NONE;
		return;
	}
	const bool as_avif = iw3_edit_offers_avif(g_edit.path, g_edit.source_hdr, g_edit.source_gain_map,
	                                          g_edit.source_bit_depth);
	char base_buf[IW3_PATH_CAP];
	const dd_string ext = sys_path_extension(g_edit.path);
	dd_string stem = g_edit.path;
	if (ext.len > 0 && g_edit.path.len > ext.len)
	{
		stem.len = g_edit.path.len - ext.len;
	}
	snprintf(base_buf, sizeof base_buf, "%.*s%s", (int)stem.len, (const char*)stem.p, as_avif ? ".avif" : ".jpg");
	char sug_buf[IW3_PATH_CAP];
	const dd_string sug = iw3_proposed_edit_path(iw3_cs(base_buf), edit_path_exists, NULL,
	                                             dd_slice_of(sug_buf, sizeof sug_buf));
	if (sug.len == 0)
	{
		g_edit.pending_action = IW3_EDIT_SAVE_NONE;
		iw3_dialog_message(IW3_ICON_ERROR, iw3_cs("Edit"), iw3_cs("A free filename could not be found."), NULL, NULL);
		return;
	}
	edit_start_save_as_dialog(g_edit.pending_action, sug);
}

static void edit_on_loss_confirm(void* ctx, uint32_t button)
{
	(void)ctx;
	/* Taken here, whatever the answer, so a later plain Save does not run it. */
	const bool current = edit_pending_action_current();
	const iw3_edit_save_action action = g_edit.pending_action;
	g_edit.pending_action = IW3_EDIT_SAVE_NONE;
	if (button == IW3_DIALOG_OK && current)
	{
		edit_start_photo_save(iw3_cs(g_edit.pending_dst_path), false, action);
	}
}

static void edit_on_unsaved_choice(void* ctx, uint32_t button)
{
	(void)ctx;
	const iw3_edit_save_action action = g_edit.pending_action;
	g_edit.pending_action = IW3_EDIT_SAVE_NONE;
	if (button == IW3_DIALOG_YES)
	{
		edit_save_current(action);
	}
	else if (button == IW3_DIALOG_NO)
	{
		iw3_image_edits_init(&g_edit.edits);
		memset(&g_edit.av_edits, 0, sizeof g_edit.av_edits);
		edit_finish_action(action, g_edit.path);
	}
	else
	{
		g_edit.has_pending_select_item = false;
	}
}

static void edit_ask_unsaved(iw3_edit_save_action action)
{
	g_edit.picker_token = 0;
	g_edit.pending_action = action;
	const dd_string fname = sys_path_file_name(g_edit.path);
	char title[IW3_LINE_CAP];
	snprintf(title, sizeof title, "%.*s has modifications.", (int)fname.len, (const char*)fname.p);
	iw3_dialog_spec spec;
	memset(&spec, 0, sizeof spec);
	spec.title = iw3_cs(title);
	spec.icon = IW3_ICON_SAVE;
	spec.text = iw3_cs("Save them before leaving?");
	spec.buttons[0] = IW3_DIALOG_YES;
	spec.buttons[1] = IW3_DIALOG_NO;
	spec.buttons[2] = IW3_DIALOG_CANCEL;
	spec.button_text[0] = iw3_cs("Save");
	spec.button_text[1] = iw3_cs("Don't Save");
	spec.default_button = IW3_DIALOG_YES;
	iw3_dialog_show(&spec, edit_on_unsaved_choice, NULL);
}

/* ---- Public Setup & Commands --------------------------------------------------------------------------------- */

void iw3_edit_view_set_targets(dd_view_string paths)
{
	edit_ensure_init();
	iw3_array_clear(&g_edit.targets);
	edit_clear_strip();
	dd_status status = iw3_array_reserve(&g_edit.targets, paths.len);
	if (status == DD_OK)
	{
		status = iw3_array_reserve(&g_edit.strip_entries, paths.len);
	}
	if (status != DD_OK)
	{
		iw3_log(iw3_cs("Edit filmstrip"), dd_status_name(status));
		return;
	}
	for (size_t i = 0; i < paths.len; ++i)
	{
		const dd_string path = iw3_intern(paths.p[i]);
		if (path.len == 0)
		{
			if (paths.p[i].len == 0)
			{
				iw3_log(iw3_cs("Edit filmstrip"), iw3_cs("Ignored an empty photo path."));
			}
			iw3_array_clear(&g_edit.targets);
			edit_clear_strip();
			return;
		}
		dd_string* slot = (dd_string*)iw3_array_push(&g_edit.targets);
		iw3_strip_entry* e = (iw3_strip_entry*)iw3_array_push(&g_edit.strip_entries);
		*slot = path;
		e->path = path;
	}
}

size_t iw3_edit_view_test_strip_placeholders(void)
{
	size_t placeholders = 0;
	for (size_t i = 0; i < g_edit.strip_entries.count; ++i)
	{
		const iw3_strip_entry* e = (const iw3_strip_entry*)iw3_array_at(&g_edit.strip_entries, i);
		if (!edit_valid_image(e->image))
		{
			++placeholders;
		}
	}
	return placeholders;
}

void iw3_edit_view_set_photo(dd_string path)
{
	edit_ensure_init();
	g_edit.is_av_mode = false;
	g_edit.av_editing = false;
	g_edit.path = iw3_intern(path);
	g_edit.index = 0;
	for (size_t i = 0; i < g_edit.targets.count; ++i)
	{
		const dd_string* p = (const dd_string*)iw3_array_at(&g_edit.targets, i);
		if (dd_string_eq(*p, g_edit.path))
		{
			g_edit.index = i;
			break;
		}
	}
	iw3_image_edits_init(&g_edit.edits);
	edit_load_photo();
}

void iw3_edit_view_open_media(dd_string path, bool edit)
{
	edit_ensure_init();
	++g_edit.load_generation;
	g_edit.loading = false;
	++g_edit.av_revision;
	if (g_edit.player != NULL)
	{
		iw3_av_player_destroy(g_edit.player);
		g_edit.player = NULL;
	}
	edit_release_tex(&g_edit.video_texture);
	g_edit.video_frame_gen = 0;
	g_edit.is_av_mode = true;
	g_edit.av_editing = edit;
	g_edit.path = iw3_intern(path);
	memset(&g_edit.av_edits, 0, sizeof g_edit.av_edits);
	g_edit.av_undo_count = 0;
	g_edit.media_position_ticks = 0;
	g_edit.scrubber_drag = 0;
	edit_populate_controls();
	edit_start_playback();
	if (edit)
	{
		edit_inspect_media();
	}
	edit_set_status_for_media();
}

void iw3_edit_view_select_item(const iw3_item* item)
{
	if (item == NULL || dd_string_eq(item->path, g_edit.path))
	{
		return;
	}
	if (!iw3_edit_view_has_changes())
	{
		iw3_edit_view_set_photo(item->path);
		return;
	}
	g_edit.pending_select_item = *item;
	g_edit.has_pending_select_item = true;
	edit_ask_unsaved(IW3_EDIT_SAVE_SELECT_ITEM);
}

static void edit_save_current(iw3_edit_save_action next)
{
	if (g_edit.saving || g_edit.loading)
	{
		return;
	}
	edit_finish_drag(false);
	g_edit.picker_token = 0;
	g_edit.pending_action = IW3_EDIT_SAVE_NONE;

	if (g_edit.is_av_mode)
	{
		if (!iw3_edit_view_edits_av())
		{
			return;
		}
		const dd_string ext = sys_path_extension(g_edit.path);
		const bool mov = iw3_text_ieq(ext, iw3_cs(".mov")) || iw3_text_ieq(ext, iw3_cs(".mp4")) ||
		                 iw3_text_ieq(ext, iw3_cs(".m4v")) || iw3_text_ieq(ext, iw3_cs(".3gp")) ||
		                 iw3_text_ieq(ext, iw3_cs(".3g2"));
		const bool same = iw3_av_edit_muxer(ext).len > 0 && (!iw3_av_edits_is_turned(&g_edit.av_edits) || mov);
		if (same && g_edit.has_source_snapshot && !g_edit.source_snapshot.read_only && !g_edit.source_snapshot.reparse)
		{
			edit_start_media_save(g_edit.path, true, next);
		}
		else
		{
			iw3_edit_view_save_as();
		}
		return;
	}

	if (!iw3_edit_view_is_photo() || !iw3_edit_view_has_changes())
	{
		return;
	}
	if (!edit_can_save(g_edit.path))
	{
		const bool as_avif = iw3_edit_offers_avif(g_edit.path, g_edit.source_hdr, g_edit.source_gain_map,
		                                          g_edit.source_bit_depth);
		const dd_string ext = sys_path_extension(g_edit.path);
		char title[128], msg[256];
		snprintf(title, sizeof title, "%.*s cannot store these changes.", (int)ext.len, (const char*)ext.p);
		snprintf(msg, sizeof msg, "The photo must be saved as a %s file instead. Choose a new filename.",
		         as_avif ? "AVIF" : "JPEG");
		g_edit.pending_action = next;
		g_edit.pending_close_version = edit_photo_version();
		if (iw3_dialog_confirm(IW3_ICON_SAVE, iw3_cs(title), iw3_cs(msg),
		                       as_avif ? iw3_cs("As AVIF") : iw3_cs("As JPEG"), edit_on_fallback_confirm,
		                       NULL) != DD_OK)
		{
			g_edit.pending_action = IW3_EDIT_SAVE_NONE;
			edit_set_status(iw3_cs("Could not show the format confirmation. Nothing was saved."));
		}
		return;
	}
	edit_start_photo_save(g_edit.path, true, next);
}

void iw3_edit_view_save_current(void)
{
	edit_save_current(IW3_EDIT_SAVE_CURRENT);
}

void iw3_edit_view_save_and_close(void)
{
	if (iw3_frame_active_view() == IW3_VIEW_TYPE_EDIT && iw3_edit_view_is_photo() && iw3_edit_view_can_save())
	{
		edit_save_current(IW3_EDIT_SAVE_CLOSE);
	}
}

void iw3_edit_view_save_and_next(bool forward)
{
	if (!iw3_edit_view_can_step())
	{
		return;
	}
	const iw3_edit_save_action act = forward ? IW3_EDIT_SAVE_NEXT : IW3_EDIT_SAVE_PREV;
	if (iw3_edit_view_has_changes())
	{
		edit_save_current(act);
		return;
	}
	edit_finish_action(act, g_edit.path);
}

bool iw3_edit_view_step(bool forward)
{
	if (!iw3_edit_view_can_step())
	{
		return false;
	}
	edit_finish_drag(false);
	const iw3_edit_save_action act = forward ? IW3_EDIT_SAVE_NEXT : IW3_EDIT_SAVE_PREV;
	if (iw3_edit_view_has_changes())
	{
		edit_ask_unsaved(act);
	}
	else
	{
		edit_finish_action(act, g_edit.path);
	}
	return true;
}

void iw3_edit_view_save_as(void)
{
	if (!iw3_edit_view_can_save_as())
	{
		return;
	}
	if (!g_edit.is_av_mode && !edit_can_save(g_edit.path))
	{
		g_edit.pending_action = IW3_EDIT_SAVE_AS;
		edit_on_fallback_confirm(NULL, IW3_DIALOG_OK);
		return;
	}
	char sug_buf[IW3_PATH_CAP];
	const dd_string sug = iw3_proposed_edit_path(g_edit.path, edit_path_exists, NULL,
	                                             dd_slice_of(sug_buf, sizeof sug_buf));
	if (sug.len == 0)
	{
		iw3_dialog_message(IW3_ICON_ERROR, iw3_cs("Edit"), iw3_cs("A free Save as filename could not be found."), NULL,
		                   NULL);
		return;
	}
	edit_start_save_as_dialog(IW3_EDIT_SAVE_AS, sug);
}

void iw3_edit_view_cancel_save(void)
{
	if (iw3_edit_view_can_cancel_save())
	{
		(void)iw3_cancel_begin(&g_edit.save_cancel); /* The new generation cancels the worker's. */
		edit_set_status(iw3_cs("Cancelling save..."));
		iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);
	}
}

void iw3_edit_view_toggle_preview(void)
{
	if (!iw3_edit_view_can_view())
	{
		return;
	}
	edit_finish_drag(false);
	g_edit.comparing = false;
	g_edit.show_result = !g_edit.show_result;
	iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);
	if (ui_view_shown(&g_edit.block.view))
	{
		ui_update(&g_edit.block.view, ID_EDIT_CANVAS);
	}
}

void iw3_edit_view_toggle_compare(void)
{
	if (!iw3_edit_view_can_view())
	{
		return;
	}
	edit_finish_drag(false);
	g_edit.comparing = !g_edit.comparing;
	iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);
	if (ui_view_shown(&g_edit.block.view))
	{
		ui_update(&g_edit.block.view, ID_EDIT_CANVAS);
	}
}

void iw3_edit_view_undo(void)
{
	if (g_edit.loading || g_edit.saving)
	{
		return;
	}
	if (g_edit.is_av_mode)
	{
		if (g_edit.scrubber_drag != 0)
		{
			edit_finish_drag(true);
			return;
		}
		if (g_edit.av_undo_count > 0)
		{
			edit_apply_av_draft(g_edit.av_undo[--g_edit.av_undo_count], false);
		}
		return;
	}
	edit_finish_drag(false);
	if (iw3_edit_history_undo(&g_edit.history, &g_edit.edits))
	{
		++g_edit.photo_revision;
		edit_populate_controls();
		edit_set_status_for_photo();
		if (ui_view_shown(&g_edit.block.view))
		{
			ui_update(&g_edit.block.view, ID_EDIT_CANVAS);
			ui_update(&g_edit.block.view, ID_EDIT_HISTOGRAM);
		}
		iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);
	}
}

void iw3_edit_view_redo(void)
{
	if (g_edit.loading || g_edit.saving || g_edit.is_av_mode)
	{
		return;
	}
	edit_finish_drag(false);
	if (iw3_edit_history_redo(&g_edit.history, &g_edit.edits))
	{
		++g_edit.photo_revision;
		edit_populate_controls();
		edit_set_status_for_photo();
		if (ui_view_shown(&g_edit.block.view))
		{
			ui_update(&g_edit.block.view, ID_EDIT_CANVAS);
			ui_update(&g_edit.block.view, ID_EDIT_HISTOGRAM);
		}
		iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);
	}
}

static void edit_commit_photo_change(const iw3_image_edits* previous, int32_t group)
{
	if (!iw3_image_edits_eq(previous, &g_edit.edits))
	{
		++g_edit.photo_revision;
	}
	iw3_edit_history_record(&g_edit.history, previous, &g_edit.edits, group);
	edit_populate_controls();
	edit_set_status_for_photo();
	if (ui_view_shown(&g_edit.block.view))
	{
		ui_update(&g_edit.block.view, ID_EDIT_CANVAS);
		ui_update(&g_edit.block.view, ID_EDIT_HISTOGRAM);
	}
	iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);
}

void iw3_edit_view_rotate_anticlockwise(void)
{
	if (g_edit.is_av_mode)
	{
		if (!iw3_edit_view_edits_av() || !g_edit.av_plan.can_rotate)
		{
			return;
		}
		iw3_av_draft_snapshot next = edit_av_snapshot();
		next.quarter_turns = (next.quarter_turns + 3) % 4;
		edit_apply_av_draft(next, true);
		return;
	}
	if (!iw3_edit_view_is_photo())
	{
		return;
	}
	const iw3_image_edits prev = g_edit.edits;
	const ld_size sz = iw3_transformed_size(edit_original_size(), &g_edit.edits);
	if (iw3_image_edits_has_crop(&g_edit.edits))
	{
		const ld_rect c = iw3_effective_crop(edit_original_size(), &g_edit.edits);
		g_edit.edits.crop = rect_xywh(c.top, sz.width - c.right, rect_h(c), rect_w(c));
	}
	const int32_t horizontal = g_edit.edits.perspective_horizontal;
	g_edit.edits.perspective_horizontal = g_edit.edits.perspective_vertical;
	g_edit.edits.perspective_vertical = -horizontal;
	g_edit.edits.rotation = (g_edit.edits.rotation + 3) % 4;
	g_edit.perspective_handles = false;
	edit_commit_photo_change(&prev, 0);
}

void iw3_edit_view_rotate_clockwise(void)
{
	if (g_edit.is_av_mode)
	{
		if (!iw3_edit_view_edits_av() || !g_edit.av_plan.can_rotate)
		{
			return;
		}
		iw3_av_draft_snapshot next = edit_av_snapshot();
		next.quarter_turns = (next.quarter_turns + 1) % 4;
		edit_apply_av_draft(next, true);
		return;
	}
	if (!iw3_edit_view_is_photo())
	{
		return;
	}
	const iw3_image_edits prev = g_edit.edits;
	const ld_size sz = iw3_transformed_size(edit_original_size(), &g_edit.edits);
	if (iw3_image_edits_has_crop(&g_edit.edits))
	{
		const ld_rect c = iw3_effective_crop(edit_original_size(), &g_edit.edits);
		g_edit.edits.crop = rect_xywh(sz.height - c.bottom, c.left, rect_h(c), rect_w(c));
	}
	const int32_t horizontal = g_edit.edits.perspective_horizontal;
	g_edit.edits.perspective_horizontal = -g_edit.edits.perspective_vertical;
	g_edit.edits.perspective_vertical = horizontal;
	g_edit.edits.rotation = (g_edit.edits.rotation + 1) % 4;
	g_edit.perspective_handles = false;
	edit_commit_photo_change(&prev, 0);
}

void iw3_edit_view_rotate_reset(void)
{
	if (g_edit.is_av_mode)
	{
		if (!iw3_edit_view_edits_av())
		{
			return;
		}
		iw3_av_draft_snapshot next = edit_av_snapshot();
		next.quarter_turns = 0;
		edit_apply_av_draft(next, true);
		return;
	}
	if (!iw3_edit_view_is_photo())
	{
		return;
	}
	const iw3_image_edits prev = g_edit.edits;
	iw3_image_edits_reset_geometry(&g_edit.edits);
	g_edit.perspective_handles = false;
	edit_commit_photo_change(&prev, 0);
}

void iw3_edit_view_color_reset(void)
{
	if (!iw3_edit_view_is_photo())
	{
		return;
	}
	const iw3_image_edits prev = g_edit.edits;
	iw3_image_edits_reset_color(&g_edit.edits);
	edit_commit_photo_change(&prev, 0);
}

typedef enum iw3_edit_auto_kind
{
	IW3_EDIT_AUTO_COLOR = 0,
	IW3_EDIT_AUTO_STRAIGHTEN,
	IW3_EDIT_AUTO_DOCUMENT
} iw3_edit_auto_kind;

typedef struct iw3_edit_auto_task
{
	iw3_edit_auto_kind kind;
	const iw3_image* source;
	iw3_image_edits geometry;
	iw3_image_edits result;
	iw3_quad corners;
	ld_size original_size;
	iw3_photo_edit_version version;
	bool found;
	bool oversized;
} iw3_edit_auto_task;

static void edit_free_auto(void* block)
{
	iw3_edit_auto_task* task = block;
	iw3_image_release(task->source);
	dd_free(iw3_alloc(), task, sizeof *task);
}

static void edit_auto_ui(dd_view_u8 payload);

static void edit_discard_auto(dd_view_u8 payload)
{
	discard_task_block(payload, edit_free_auto);
}

static const iw3_disposable_task edit_auto_ui_task = {edit_auto_ui, edit_discard_auto};

static void edit_auto_ui(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_edit_auto_task*))
	{
		return;
	}
	iw3_edit_auto_task* task = NULL;
	memcpy(&task, payload.p, sizeof task);
	const bool current = edit_photo_version_current(task->version);
	s_auto_result_seen = true;
	s_auto_result_found = task->found;
	s_auto_result_current = current;
	if (current)
	{
		if (!task->found)
		{
			switch (task->kind)
			{
			case IW3_EDIT_AUTO_COLOR:
				edit_set_status(iw3_cs("This photo has no visible pixels to adjust automatically."));
				break;
			case IW3_EDIT_AUTO_STRAIGHTEN:
				edit_set_status(iw3_cs("This photo has too few straight edges to straighten automatically."));
				break;
			case IW3_EDIT_AUTO_DOCUMENT:
				edit_set_status(
					task->oversized
						? iw3_cs(
							  "The detected perspective exceeds the supported image size. Adjust the corners manually.")
						: iw3_cs(
							  "No document detected. A complete, contrasting four-sided page is required; adjust perspective corners manually."));
				break;
			}
		}
		else
		{
			const iw3_image_edits previous = g_edit.edits;
			switch (task->kind)
			{
			case IW3_EDIT_AUTO_COLOR:
			case IW3_EDIT_AUTO_STRAIGHTEN: g_edit.edits = task->result; break;
			case IW3_EDIT_AUTO_DOCUMENT:
				g_edit.edits.has_perspective = true;
				g_edit.edits.perspective = task->corners;
				g_edit.edits.perspective_horizontal = 0;
				g_edit.edits.perspective_vertical = 0;
				g_edit.edits.crop = (ld_rect){0, 0, 0, 0};
				g_edit.edits.straighten = 0;
				g_edit.perspective_handles = true;
				g_edit.show_result = false;
				break;
			}
			edit_commit_photo_change(&previous, 0);
		}
	}
	edit_free_auto(task);
}

static void edit_auto_worker(void* block)
{
	iw3_edit_auto_task* task = block;
	switch (task->kind)
	{
	case IW3_EDIT_AUTO_COLOR: task->found = iw3_auto_color(task->source, &task->result); break;
	case IW3_EDIT_AUTO_STRAIGHTEN:
	{
		iw3_image* current = iw3_apply_image_edits(task->source, &task->geometry, true, NULL, iw3_bytes_empty());
		task->found = current != NULL && iw3_auto_straighten(current, &task->result);
		iw3_image_release(current);
		break;
	}
	case IW3_EDIT_AUTO_DOCUMENT:
	{
		task->found = iw3_detect_document(task->source, &task->corners);
		if (task->found)
		{
			const ld_size size = iw3_perspective_size(task->original_size, task->corners);
			task->found = size.width >= 2 && size.height >= 2;
			task->oversized = !task->found;
		}
		break;
	}
	}
	if (iw3_ui_post_disposable(&edit_auto_ui_task, IW3_PAYLOAD(task)) != DD_OK)
	{
		edit_free_auto(task);
	}
}

static void edit_queue_auto(iw3_edit_auto_kind kind)
{
	if (!iw3_edit_view_is_photo())
	{
		return;
	}
	const iw3_image* source = edit_valid_image(g_edit.preview_source.image) ? g_edit.preview_source.image
	                                                                        : g_edit.source;
	iw3_edit_auto_task* task = dd_alloc(iw3_alloc(), sizeof *task);
	if (task == NULL)
	{
		edit_set_status(iw3_cs("Automatic adjustment could not be started. The draft has been kept."));
		return;
	}
	memset(task, 0, sizeof *task);
	task->kind = kind;
	s_auto_result_seen = false;
	task->source = iw3_image_retain(source);
	task->result = g_edit.edits;
	task->geometry = source == g_edit.source ? g_edit.edits
	                                         : iw3_scaled_edits(&g_edit.edits, edit_original_size(),
	                                                            (ld_size){source->pixels.width, source->pixels.height});
	task->original_size = edit_original_size();
	task->version = edit_photo_version();
	task->geometry.straighten = 0;
	task->geometry.crop = (ld_rect){0, 0, 0, 0};
	iw3_image_edits_reset_color(&task->geometry);
	edit_set_status(kind == IW3_EDIT_AUTO_COLOR
	                    ? iw3_cs("Analyzing colour...")
	                    : (kind == IW3_EDIT_AUTO_STRAIGHTEN ? iw3_cs("Looking for straight edges...")
	                                                        : iw3_cs("Looking for a document...")));
	if (iw3_async_post_owned(IW3_QUEUE_IMAGE, edit_auto_worker, task, edit_free_auto) != DD_OK)
	{
		edit_set_status(iw3_cs("The image worker is unavailable. The draft has been kept."));
	}
}

void iw3_edit_view_auto_color(void)
{
	edit_queue_auto(IW3_EDIT_AUTO_COLOR);
}

void iw3_edit_view_auto_straighten(void)
{
	edit_queue_auto(IW3_EDIT_AUTO_STRAIGHTEN);
}

void iw3_edit_view_auto_document(void)
{
	edit_queue_auto(IW3_EDIT_AUTO_DOCUMENT);
}

bool iw3_edit_view_auto_result_for_tests(bool* found, bool* current)
{
	if (found != NULL)
	{
		*found = s_auto_result_found;
	}
	if (current != NULL)
	{
		*current = s_auto_result_current;
	}
	return s_auto_result_seen;
}

bool iw3_edit_view_save_media_copy_for_tests(dd_string path)
{
	return edit_start_media_save(path, false, IW3_EDIT_SAVE_AS);
}

const iw3_playback_status* iw3_edit_view_playback_for_tests(void)
{
	return iw3_av_player_status(g_edit.player);
}

void iw3_edit_view_set_av_plan_for_tests(const iw3_av_edit_plan* plan)
{
	edit_ensure_init();
	if (plan == NULL)
	{
		return;
	}
	g_edit.av_plan.readable = plan->readable;
	g_edit.av_plan.can_edit = plan->can_edit;
	g_edit.av_plan.has_video = plan->has_video;
	g_edit.av_plan.has_audio = plan->has_audio;
	g_edit.av_plan.can_rotate = plan->can_rotate;
	g_edit.av_plan.exact_start = plan->exact_start;
	g_edit.av_plan.can_index_first = plan->can_index_first;
	g_edit.av_plan.duration = plan->duration;
	iw3_array_copy(&g_edit.av_plan.dropped, &plan->dropped);
	g_edit.is_av_mode = plan->can_edit;
	g_edit.av_editing = plan->can_edit;
}

void iw3_edit_view_reset(void)
{
	if (g_edit.player != NULL)
	{
		iw3_av_player_destroy(g_edit.player);
		g_edit.player = NULL;
	}
	edit_clear_strip();
	iw3_array_free(&g_edit.targets);
	iw3_array_free(&g_edit.strip_entries);
	iw3_image_release(g_edit.source);
	iw3_image_release(g_edit.rendered_preview);
	iw3_preview_source_free(&g_edit.preview_source);
	iw3_edit_history_free(&g_edit.history);
	iw3_av_edit_plan_free(&g_edit.av_plan);
	iw3_av_edit_plan_free(&g_edit.av_mp4_plan);
	edit_release_tex(&g_edit.preview_texture);
	edit_release_tex(&g_edit.rendered_texture);
	edit_release_tex(&g_edit.video_texture);
	const ui_view view = g_edit.block.view;
	const uint32_t wants[4] = {g_edit.block.canvas.wants, g_edit.block.histogram_canvas.wants,
	                           g_edit.block.scrubber_canvas.wants, g_edit.block.media_canvas.wants};
	memset(&g_edit, 0, sizeof g_edit);
	g_edit.block.view = (ui_view){.def = view.def, .count = view.count, .size = view.size, .name = view.name};
	g_edit.block.canvas.wants = wants[0];
	g_edit.block.histogram_canvas.wants = wants[1];
	g_edit.block.scrubber_canvas.wants = wants[2];
	g_edit.block.media_canvas.wants = wants[3];
	g_edit.block.media_volume_slider.value = 100.0;
}

static void edit_set_test_source_common(dd_string path, const iw3_image* image)
{
	edit_ensure_init();
	++g_edit.load_generation;
	g_edit.loading = false;
	g_edit.is_av_mode = false;
	g_edit.path = iw3_intern(path);
	if (image != NULL)
	{
		iw3_image_retain(image);
	}
	iw3_image_release(g_edit.source);
	g_edit.source = image;
	g_edit.has_source_snapshot = iw3_snapshot_file(path, &g_edit.source_snapshot);
	g_edit.has_source_digest = iw3_file_digest(path, NULL, 0, g_edit.source_digest);
}

void iw3_edit_view_prepare_for_tests(dd_string path, const iw3_image* preview)
{
	edit_set_test_source_common(path, preview);
	iw3_edit_view_set_targets((dd_view_string){&g_edit.path, 1});
	iw3_image_edits_init(&g_edit.edits);
	iw3_edit_history_clear(&g_edit.history);
	g_edit.image_bounds = (ld_rect){10, 10, 210, 170};
}

void iw3_edit_view_set_source_for_tests(dd_string path, const iw3_image* image)
{
	edit_set_test_source_common(path, image);
	g_edit.edits.brightness = 20;
}

bool iw3_edit_view_save_to(dd_string path, bool create_backup)
{
	edit_ensure_init();
	edit_finish_drag(false);
	iw3_edit_save_task* task = (iw3_edit_save_task*)dd_alloc(iw3_alloc_process(), sizeof(iw3_edit_save_task));
	if (task == NULL)
	{
		return false;
	}
	dd_string err = iw3_string_empty();
	if (!edit_init_photo_save_task(task, path, create_backup, IW3_EDIT_SAVE_NONE, &err))
	{
		dd_free(iw3_alloc_process(), task, sizeof(iw3_edit_save_task));
		return false;
	}
	g_edit.saving = true;
	edit_run_photo_save(task);
	g_edit.saving = false;
	const bool ok = task->success;
	dd_free(iw3_alloc_process(), task, sizeof(iw3_edit_save_task));
	return ok;
}

bool iw3_edit_view_offers_webp_for_tests(void)
{
	return edit_format_writable(IW3_SAVE_WEBP);
}

dd_string iw3_edit_view_path(void)
{
	return g_edit.path;
}

void iw3_edit_view_lose_decode_for_tests(void)
{
	edit_ensure_init();
	iw3_image_release(g_edit.source);
	g_edit.source = NULL;
	g_edit.loading = false;
}

void iw3_edit_view_mouse_for_tests(ui_input_kind kind, ld_point pt, bool dragging)
{
	edit_ensure_init();
	ui_input in;
	memset(&in, 0, sizeof in);
	in.kind = kind;
	in.at = (ld_pointf){(float)pt.x, (float)pt.y};
	in.button = (kind == UI_IN_POINTER_DOWN || kind == UI_IN_POINTER_UP || dragging) ? UI_POINTER_LEFT : 0;
	(void)edit_photo_canvas_pointer(&in);
}

bool iw3_edit_view_dragging_for_tests(void)
{
	return g_edit.dragging_compare || g_edit.crop_drag != IW3_CROP_HANDLE_NONE || g_edit.corner_drag >= 0 ||
	       g_edit.tone_handle >= 0;
}

void iw3_edit_view_cancel_for_tests(void)
{
	edit_ensure_init();
	(void)edit_escape(edit_vs());
}

void iw3_edit_view_corners_for_tests(void)
{
	edit_ensure_init();
	g_edit.perspective_handles = true;
}

/* ---- Canvas Painting ----------------------------------------------------------------------------------------- */

static void edit_draw_text(const ui_paint_event* p, draw_text_style style, dd_string text, ld_rect px,
                           draw_color colour)
{
	const int32_t w = rect_w(px);
	const int32_t h = rect_h(px);
	if (text.len == 0 || w <= 0 || h <= 0 || p->text == NULL || p->scratch == NULL)
	{
		return;
	}
	draw_font_desc desc;
	memset(&desc, 0, sizeof desc);
	desc.family = iw3_cs("Segoe UI, sans-serif");
	desc.size = 13.0f * (p->scale > 0.0f ? p->scale : 1.0f);
	desc.exact_size = true;
	draw_font font = 0;
	if (draw_font_make(p->text, &desc, &font) != DD_OK || font == 0)
	{
		return;
	}
	const draw_text_layout* layout = NULL;
	if (draw_text_layout_build(p->text, p->scratch, font, style, text, w, h, &layout) == DD_OK && layout != NULL)
	{
		draw_list_text(p->rec, layout, (ld_point){px.left, px.top}, colour, (draw_highlight_view){NULL, 0});
	}
}

static void edit_paint_histogram(const ui_paint_event* p)
{
	const float scale = p->scale;
	const ld_rectf bounds = g_edit.block.histogram_canvas.control.bounds;
	const int32_t pad = IW3_EDIT_HISTOGRAM_PAD;
	const int32_t baseline = (int32_t)bounds.height - 19;
	const int32_t width = max_i32(1, (int32_t)bounds.width - pad * 2);
	const int32_t height = max_i32(1, baseline - pad);

	draw_list_fill_rounded_rect(p->rec, canvas_px(p, rect_xywh(0, 0, (int32_t)bounds.width, baseline)),
	                            (int32_t)(4.0f * scale), draw_color_rgba8(0, 0, 0, 64));

	const double peak = (double)iw3_edit_histogram_peak(&g_edit.histogram);
	const draw_color ch_colors[3] = {
		draw_color_rgba8(234, 73, 82, 153),
		draw_color_rgba8(47, 183, 108, 153),
		draw_color_rgba8(85, 140, 251, 153),
	};
	for (int32_t c = 0; c < 3; ++c)
	{
		for (int32_t bin = 0; bin < IW3_EDIT_HISTOGRAM_LEVELS; ++bin)
		{
			const int32_t bar = (int32_t)((double)height * sqrt((double)g_edit.histogram.counts[c][bin] / peak));
			if (bar > 0)
			{
				const int32_t x0 = pad + width * bin / IW3_EDIT_HISTOGRAM_LEVELS;
				const int32_t x1 = pad + width * (bin + 1) / IW3_EDIT_HISTOGRAM_LEVELS;
				draw_list_fill_rect(p->rec, canvas_px(p, rect_xywh(x0, baseline - bar, max_i32(1, x1 - x0), bar)),
				                    ch_colors[c]);
			}
		}
	}

	const int32_t vals[3] = {g_edit.edits.darks, g_edit.edits.midtones, g_edit.edits.lights};
	const draw_color shades[3] = {
		draw_color_rgba8(0, 0, 0, 255),
		draw_color_rgba8(128, 128, 128, 255),
		draw_color_rgba8(255, 255, 255, 255),
	};
	const ui_theme* theme = iw3_theme_current();
	const float half = 6.0f * scale;
	const float top = (float)p->pixels.top + (float)(baseline + 2) * scale;
	const float bot = top + 12.0f * scale;
	for (int32_t i = 0; i < 3; ++i)
	{
		const float hx = (float)p->pixels.left +
		                 (float)(pad + round_f64_i32(iw3_edit_tone_handle_position(i, vals[i]) * (double)width)) *
		                     scale;
		const ld_pointf tri[3] = {{hx, top}, {hx + half, bot}, {hx - half, bot}};
		draw_polygon_style st;
		memset(&st, 0, sizeof st);
		st.fill = draw_paint_solid(shades[i]);
		st.border = (i == g_edit.tone_handle) ? ui_color_draw(theme->accent)
		                                      : iw3_theme_draw_color(IW3_ROLE_WINDOW_TEXT);
		st.border_width = scale;
		draw_list_polygon(p->rec, (draw_pointf_view){tri, 3}, &st);
	}
}

static size_t edit_strip_capacity(void)
{
	return (size_t)max_i32(1, (rect_w(g_edit.strip_bounds) + 4) / (IW3_EDIT_STRIP_TILE + 4));
}

static ld_rect edit_strip_thumb(size_t capacity)
{
	const ld_rect track = g_edit.strip_track;
	const int32_t width = rect_w(track);
	if (width <= 0 || capacity >= g_edit.targets.count)
	{
		return (ld_rect){0};
	}
	const int32_t thumb = clamp_i32((int32_t)((uint64_t)width * capacity / g_edit.targets.count), min_i32(width, 28),
	                                width);
	const int32_t offset = (int32_t)((uint64_t)(width - thumb) * g_edit.strip_first /
	                                 (g_edit.targets.count - capacity));
	return rect_xywh(track.left + offset, track.top, thumb, rect_h(track));
}

static void edit_paint_strip_rails(const ui_paint_event* p, size_t capacity)
{
	const ui_theme* theme = iw3_theme_current();
	const ld_rect photo = scale_rect(g_edit.photo_bounds, p->scale);
	const int32_t width = rect_w(photo);
	const int32_t gap = (int32_t)lroundf((float)width * 0.03f);
	const int32_t y = photo.bottom;
	const bool resize_hot = g_edit.strip_resize_hot || g_edit.strip_resizing;
	const int32_t centre = photo.left + width / 2;
	const int32_t step = max_i32(1, (int32_t)lroundf(6.0f * p->scale));
	const int32_t half = max_i32(1, (int32_t)((resize_hot ? 4.5f : 3.0f) * p->scale * 0.5f));
	const int32_t size = 2 * half + 1;
	const int32_t length = width / 2 - gap - 2 * step;
	if (length > 0)
	{
		draw_list_fill_rect(p->rec, rect_xywh(photo.left + gap, y, length, 1), ui_color_draw(theme->divider));
		draw_list_fill_rect(p->rec, rect_xywh(centre + 2 * step, y, length, 1), ui_color_draw(theme->divider));
	}
	for (int32_t i = -1; i <= 1; ++i)
	{
		draw_list_fill_rounded_rect(p->rec, rect_xywh(centre + i * step - half, y - half, size, size), half + 1,
		                            ui_color_draw(resize_hot ? theme->scroll_thumb_hover : theme->scroll_thumb));
	}

	ld_rect thumb = scale_rect(edit_strip_thumb(capacity), p->scale);
	if (rect_w(thumb) > 0)
	{
		const bool scroll_hot = g_edit.strip_scroll_hot || g_edit.strip_scrolling;
		const int32_t h = min_i32(rect_h(thumb), max_i32(1, (int32_t)lroundf((scroll_hot ? 7.0f : 3.0f) * p->scale)));
		thumb.top += (rect_h(thumb) - h) / 2;
		thumb.bottom = thumb.top + h;
		draw_list_fill_rounded_rect(p->rec, thumb, h / 2,
		                            ui_color_draw(scroll_hot ? theme->scroll_thumb_hover : theme->scroll_thumb));
	}
}

static void edit_paint_strip(const ui_paint_event* p)
{
	const float scale = p->scale;
	const int32_t step = IW3_EDIT_STRIP_TILE + 4;
	const size_t count = edit_strip_capacity();
	const size_t last = g_edit.targets.count > count ? g_edit.targets.count - count : 0;
	if (g_edit.strip_shown != g_edit.index)
	{
		if (g_edit.index < g_edit.strip_first)
		{
			g_edit.strip_first = g_edit.index;
		}
		else if (g_edit.index >= g_edit.strip_first + count)
		{
			g_edit.strip_first = g_edit.index + 1 - count;
		}
		g_edit.strip_shown = g_edit.index;
	}
	if (g_edit.strip_first > last)
	{
		g_edit.strip_first = last;
	}

	const draw_color text_clr = iw3_theme_draw_color(IW3_ROLE_WINDOW_TEXT);
	const draw_color accent = iw3_theme_draw_color(IW3_ROLE_HIGHLIGHT);
	const draw_color win_clr = iw3_theme_draw_color(IW3_ROLE_WINDOW);
	const draw_color hover_clr = iw3_theme_draw_color(IW3_ROLE_HOVER);
	const draw_color gray_clr = iw3_theme_draw_color(IW3_ROLE_GRAY_TEXT);
	draw_textures* const textures = iw3_items_textures();

	for (size_t i = g_edit.strip_first; i < g_edit.targets.count && i < g_edit.strip_first + count; ++i)
	{
		const ld_rect cell = rect_xywh(g_edit.strip_bounds.left + (int32_t)(i - g_edit.strip_first) * step,
		                               g_edit.strip_bounds.top, IW3_EDIT_STRIP_TILE, rect_h(g_edit.strip_bounds));
		if (i == g_edit.index)
		{
			draw_list_fill_rounded_rect(p->rec, scale_rect(cell, scale), (int32_t)(6.0f * scale), accent);
			const ld_rect inner = rect_xywh(cell.left + 3, cell.top + 3, rect_w(cell) - 6, rect_h(cell) - 6);
			draw_list_fill_rounded_rect(p->rec, scale_rect(inner, scale), (int32_t)(4.0f * scale), win_clr);
		}
		else if ((int32_t)i == g_edit.strip_hot)
		{
			draw_list_fill_rounded_rect(p->rec, scale_rect(cell, scale), (int32_t)(6.0f * scale), hover_clr);
		}

		const ld_rect pic = rect_xywh(cell.left + 8, cell.top + 8, max_i32(0, rect_w(cell) - 16),
		                              max_i32(0, rect_h(cell) - 38));
		iw3_strip_entry* e = (iw3_strip_entry*)iw3_array_at(&g_edit.strip_entries, i);
		if (!e->requested)
		{
			edit_request_strip_picture(i);
		}
		if (edit_valid_image(e->image) && textures != NULL)
		{
			if (e->texture.generation == 0)
			{
				draw_textures_put(textures, iw3_image_view(e->image), &e->texture);
			}
			if (e->texture.generation != 0)
			{
				const ld_rect dst = fit_centered((ld_size){e->image->pixels.width, e->image->pixels.height}, pic);
				draw_list_image(p->rec, e->texture, scale_rect(dst, scale), (ld_rect){0, 0, 0, 0}, 0, 1.0f,
				                DRAW_SAMPLER_BILINEAR);
			}
		}
		else
		{
			const ld_rect r = scale_rect(pic, scale);
			draw_list_fill_rect(p->rec, r, draw_color_with_alpha(gray_clr, 32));
		}

		const dd_string fname = sys_path_file_name(e->path);
		const ld_rect txt_r = scale_rect(rect_xywh(cell.left + 4, pic.bottom + 6, rect_w(cell) - 8, 20), scale);
		edit_draw_text(p, DRAW_TEXT_SINGLE_LINE_CENTRE, fname, txt_r, text_clr);
	}
	edit_paint_strip_rails(p, count);
}

static ld_rect edit_displayed_crop(void)
{
	const ld_size orig = edit_original_size();
	const ld_size frame = iw3_transformed_size(orig, &g_edit.edits);
	const ld_rect crop = iw3_effective_crop(orig, &g_edit.edits);
	const int32_t ibw = rect_w(g_edit.image_bounds);
	const int32_t ibh = rect_h(g_edit.image_bounds);
	if (frame.width <= 0 || frame.height <= 0 || ibw <= 0 || ibh <= 0)
	{
		return (ld_rect){0, 0, 0, 0};
	}
	const int32_t x0 = g_edit.image_bounds.left + (int32_t)((double)crop.left * (double)ibw / (double)frame.width);
	const int32_t y0 = g_edit.image_bounds.top + (int32_t)((double)crop.top * (double)ibh / (double)frame.height);
	const int32_t x1 = g_edit.image_bounds.left + (int32_t)((double)crop.right * (double)ibw / (double)frame.width);
	const int32_t y1 = g_edit.image_bounds.top + (int32_t)((double)crop.bottom * (double)ibh / (double)frame.height);
	return rect_xywh(x0, y0, max_i32(1, x1 - x0), max_i32(1, y1 - y0));
}

static void edit_paint_photo_canvas(const ui_paint_event* p)
{
	const float scale = p->scale;
	const ld_rectf bf = g_edit.block.canvas.control.bounds;
	const ld_rect bounds = rect_xywh(0, 0, (int32_t)bf.width, (int32_t)bf.height);
	const draw_color face = iw3_theme_draw_color(IW3_ROLE_FACE);
	const draw_color gray = iw3_theme_draw_color(IW3_ROLE_GRAY_TEXT);
	const draw_color text_clr = iw3_theme_draw_color(IW3_ROLE_WINDOW_TEXT);
	const draw_color accent = iw3_theme_draw_color(IW3_ROLE_HIGHLIGHT);

	memset(&g_edit.image_bounds, 0, sizeof g_edit.image_bounds);
	memset(&g_edit.compare_handle_bounds, 0, sizeof g_edit.compare_handle_bounds);

	const int32_t desired = g_edit.strip_height > 0 ? g_edit.strip_height : IW3_EDIT_STRIP_MAX_H;
	const int32_t strip_h = g_edit.targets.count > 1 ? min_i32(desired, rect_h(bounds) / 3) : 0;
	g_edit.photo_bounds = rect_xywh(0, 0, rect_w(bounds), max_i32(0, rect_h(bounds) - strip_h));
	const int32_t track_height = strip_h > 2 * IW3_EDIT_STRIP_RAIL ? IW3_EDIT_STRIP_RAIL : 0;
	g_edit.strip_bounds = rect_xywh(0, g_edit.photo_bounds.bottom + 6, rect_w(bounds),
	                                max_i32(0, strip_h - 6 - track_height));
	g_edit.strip_track = rect_xywh(4, bounds.bottom - track_height, max_i32(0, rect_w(bounds) - 8), track_height);

	draw_list_fill_rect(p->rec, scale_rect(g_edit.photo_bounds, scale), face);
	if (strip_h > 0)
	{
		edit_paint_strip(p);
	}

	if (!edit_valid_image(g_edit.source))
	{
		edit_draw_text(p, DRAW_TEXT_SINGLE_LINE_CENTRE,
		               g_edit.loading ? iw3_cs("Loading...") : iw3_cs("No photo to edit."),
		               scale_rect(g_edit.photo_bounds, scale), gray);
		return;
	}

	const int32_t pbw = rect_w(g_edit.photo_bounds);
	const int32_t pbh = rect_h(g_edit.photo_bounds);
	const int32_t hpad = pbw >= 180 ? 38 : 8;
	const bool swaps = (g_edit.edits.rotation % 2) != 0;
	const ld_size pane_for_preview = {max_i32(1, pbw - 2 * hpad), max_i32(1, pbh - 16)};
	if (iw3_preview_source_update(&g_edit.preview_source, g_edit.source,
	                              swaps ? (ld_size){pane_for_preview.height, pane_for_preview.width}
	                                    : pane_for_preview))
	{
		edit_release_tex(&g_edit.preview_texture);
	}
	const iw3_image* preview = g_edit.preview_source.image;
	if (!edit_valid_image(preview))
	{
		return;
	}

	const iw3_image_edits prev_edits = iw3_scaled_edits(&g_edit.edits, edit_original_size(),
	                                                    (ld_size){preview->pixels.width, preview->pixels.height});
	const bool show_cropped = g_edit.show_result || g_edit.comparing || g_edit.holding_compare;
	const bool selecting_corners = g_edit.perspective_handles && !show_cropped;
	const iw3_image* shown = preview;

	if (!selecting_corners && !iw3_image_edits_is_empty(&prev_edits))
	{
		const ld_size psz = {preview->pixels.width, preview->pixels.height};
		if (g_edit.rendered_preview == NULL || g_edit.rendered_source_size.width != psz.width ||
		    g_edit.rendered_source_size.height != psz.height ||
		    !iw3_image_edits_eq(&g_edit.rendered_edits, &prev_edits) || g_edit.rendered_cropped != show_cropped)
		{
			iw3_image_release(g_edit.rendered_preview);
			g_edit.rendered_preview = iw3_apply_image_edits(preview, &prev_edits, show_cropped, NULL,
			                                                iw3_bytes_empty());
			g_edit.rendered_source_size = psz;
			g_edit.rendered_edits = prev_edits;
			g_edit.rendered_cropped = show_cropped;
			edit_release_tex(&g_edit.rendered_texture);
		}
		shown = g_edit.rendered_preview;
	}
	if (!edit_valid_image(shown))
	{
		return;
	}

	g_edit.histogram = iw3_edit_histogram_from_image(shown);
	draw_textures* const textures = iw3_items_textures();
	if (textures != NULL)
	{
		if (g_edit.preview_texture.generation == 0)
		{
			draw_textures_put(textures, iw3_image_view(preview), &g_edit.preview_texture);
		}
		if (shown != preview && g_edit.rendered_texture.generation == 0)
		{
			draw_textures_put(textures, iw3_image_view(shown), &g_edit.rendered_texture);
		}
	}
	const draw_texture_ref shown_tex = (shown == preview) ? g_edit.preview_texture : g_edit.rendered_texture;
	const ld_rect inset = rect_xywh(hpad, 8, max_i32(1, pbw - 2 * hpad), max_i32(1, pbh - 16));

	if (g_edit.show_result && !g_edit.comparing && !g_edit.holding_compare)
	{
		const int32_t half = rect_w(inset) / 2;
		const ld_rect before = rect_xywh(inset.left, inset.top, max_i32(1, half - 3), rect_h(inset));
		const ld_rect after = rect_xywh(inset.left + half + 3, inset.top, max_i32(1, half - 3), rect_h(inset));
		if (g_edit.preview_texture.generation != 0)
		{
			draw_list_image(p->rec, g_edit.preview_texture,
			                scale_rect(fit_centered((ld_size){preview->pixels.width, preview->pixels.height}, before),
			                           scale),
			                (ld_rect){0, 0, 0, 0}, 0, 1.0f, DRAW_SAMPLER_BICUBIC);
		}
		if (shown_tex.generation != 0)
		{
			draw_list_image(p->rec, shown_tex,
			                scale_rect(fit_centered((ld_size){shown->pixels.width, shown->pixels.height}, after),
			                           scale),
			                (ld_rect){0, 0, 0, 0}, 0, 1.0f, DRAW_SAMPLER_BICUBIC);
		}
		return;
	}

	const ld_rect fitted = fit_centered((ld_size){shown->pixels.width, shown->pixels.height}, inset);
	g_edit.image_bounds = fitted;
	if (shown_tex.generation != 0)
	{
		draw_list_image(p->rec, shown_tex, scale_rect(fitted, scale), (ld_rect){0, 0, 0, 0}, 0, 1.0f,
		                DRAW_SAMPLER_BICUBIC);
	}

	int32_t compare_x;
	if (g_edit.comparing || g_edit.holding_compare)
	{
		compare_x = round_f64_i32((double)pbw * g_edit.comparison_pos);
		const ld_rect before_clip = scale_rect(rect_xywh(0, 0, compare_x, pbh), scale);
		draw_list_clip_push(p->rec, before_clip);
		draw_list_fill_rect(p->rec, before_clip, face);
		if (g_edit.preview_texture.generation != 0)
		{
			draw_list_image(p->rec, g_edit.preview_texture,
			                scale_rect(fit_centered((ld_size){preview->pixels.width, preview->pixels.height}, inset),
			                           scale),
			                (ld_rect){0, 0, 0, 0}, 0, 1.0f, DRAW_SAMPLER_BICUBIC);
		}
		draw_list_clip_pop(p->rec);
		draw_list_fill_rect(p->rec, scale_rect(rect_xywh(compare_x - 1, 0, 2, pbh), scale), text_clr);
	}
	else
	{
		compare_x = iw3_edit_compare_rest_x(fitted.left, 26, 4, 1);
	}

	const int32_t cy = pbh / 2;
	g_edit.compare_handle_bounds = rect_xywh(compare_x - 13, cy - 13, 26, 26);
	const ld_rect hpx = scale_rect(g_edit.compare_handle_bounds, scale);
	draw_list_fill_ellipse(p->rec, hpx, accent);
	draw_list_ellipse(p->rec, hpx, scale, iw3_theme_draw_color(IW3_ROLE_HIGHLIGHT_TEXT));

	if (g_edit.comparing || g_edit.holding_compare || g_edit.loading || g_edit.saving)
	{
		return;
	}

	const draw_color win_clr = iw3_theme_draw_color(IW3_ROLE_WINDOW);
	if (selecting_corners)
	{
		const iw3_quad q = g_edit.edits.has_perspective ? g_edit.edits.perspective : iw3_quad_whole_picture;
		ld_pointf pts[4];
		const int32_t fw = rect_w(fitted);
		const int32_t fh = rect_h(fitted);
		for (int32_t i = 0; i < 4; ++i)
		{
			pts[i] = (ld_pointf){(float)(fitted.left + q.corners[i].x * (double)(fw - 1)) * scale,
			                     (float)(fitted.top + q.corners[i].y * (double)(fh - 1)) * scale};
		}
		draw_polygon_style pst;
		memset(&pst, 0, sizeof pst);
		pst.border = accent;
		pst.border_width = 2.0f * scale;
		draw_list_polygon(p->rec, (draw_pointf_view){pts, 4}, &pst);
		for (int32_t i = 0; i < 4; ++i)
		{
			const ld_rect box = rect_xywh((int32_t)pts[i].x - (int32_t)(5.0f * scale),
			                              (int32_t)pts[i].y - (int32_t)(5.0f * scale), (int32_t)(11.0f * scale),
			                              (int32_t)(11.0f * scale));
			draw_list_fill_rect(p->rec, box, win_clr);
			draw_list_stroke_rect(p->rec, box, max_i32(2, (int32_t)(2.0f * scale)), accent);
		}
	}
	else
	{
		const ld_rect crop = edit_displayed_crop();
		draw_list_fill_border(p->rec, scale_rect(crop, scale), scale_rect(fitted, scale),
		                      draw_color_rgba8(0, 0, 0, 125), draw_color_rgba8(0, 0, 0, 125));
		if (g_edit.crop_drag != IW3_CROP_HANDLE_NONE)
		{
			for (int32_t t = 1; t <= 2; ++t)
			{
				draw_list_fill_rect(p->rec,
				                    scale_rect(rect_xywh(crop.left + rect_w(crop) * t / 3, crop.top, 1, rect_h(crop)),
				                               scale),
				                    draw_color_rgba8(255, 255, 255, 145));
				draw_list_fill_rect(p->rec,
				                    scale_rect(rect_xywh(crop.left, crop.top + rect_h(crop) * t / 3, rect_w(crop), 1),
				                               scale),
				                    draw_color_rgba8(255, 255, 255, 145));
			}
		}
		draw_list_stroke_rect(p->rec, scale_rect(crop, scale), max_i32(2, (int32_t)(2.0f * scale)), accent);
		const int32_t xs[3] = {crop.left, crop.left + rect_w(crop) / 2, crop.right};
		const int32_t ys[3] = {crop.top, crop.top + rect_h(crop) / 2, crop.bottom};
		for (int32_t xi = 0; xi < 3; ++xi)
		{
			for (int32_t yi = 0; yi < 3; ++yi)
			{
				if (xi == 1 && yi == 1)
				{
					continue;
				}
				const ld_rect box = scale_rect(rect_xywh(xs[xi] - 5, ys[yi] - 5, 11, 11), scale);
				draw_list_fill_rect(p->rec, box, win_clr);
				draw_list_stroke_rect(p->rec, box, max_i32(2, (int32_t)(2.0f * scale)), accent);
			}
		}
	}
}

static void edit_paint_media_canvas(const ui_paint_event* p)
{
	const ld_rectf bf = g_edit.block.media_canvas.control.bounds;
	const ld_rect bounds = rect_xywh(0, 0, (int32_t)bf.width, (int32_t)bf.height);
	draw_list_fill_rect(p->rec, p->pixels, draw_color_rgba8(0, 0, 0, 255));

	if (g_edit.video_texture.generation != 0 && g_edit.playback.has_video)
	{
		uint32_t gen = 0;
		const iw3_image* frame = g_edit.player != NULL ? iw3_av_player_picture(g_edit.player, &gen) : NULL;
		if (frame != NULL)
		{
			const ld_rect dst = fit_centered((ld_size){frame->pixels.width, frame->pixels.height}, bounds);
			draw_list_image(p->rec, g_edit.video_texture, canvas_px(p, dst), (ld_rect){0, 0, 0, 0}, 0, 1.0f,
			                DRAW_SAMPLER_BILINEAR);
			iw3_image_release(frame);
			return;
		}
	}

	dd_string msg = {NULL, 0};
	if (g_edit.playback.state == IW3_PLAYBACK_ERROR)
	{
		msg = iw3_cs(g_edit.playback.error);
	}
	else if (g_edit.player == NULL || g_edit.playback.state == IW3_PLAYBACK_OPENING)
	{
		msg = iw3_cs("Opening media...");
	}
	else if (!g_edit.playback.has_video)
	{
		msg = sys_path_file_name(g_edit.path);
	}
	if (msg.len > 0)
	{
		edit_draw_text(p, DRAW_TEXT_SINGLE_LINE_CENTRE, msg, p->pixels, draw_color_rgba8(230, 230, 230, 255));
	}
}

static void edit_paint_scrubber(const ui_paint_event* p)
{
	const ld_rectf bf = g_edit.block.scrubber_canvas.control.bounds;
	g_edit.timeline_rect = rect_xywh(0, 0, (int32_t)bf.width, (int32_t)bf.height);
	draw_list_fill_rect(p->rec, canvas_px(p, g_edit.timeline_rect), iw3_theme_draw_color(IW3_ROLE_FACE));

	if (!g_edit.av_editing)
	{
		return;
	}
	g_edit.scrubber_rect = rect_xywh(16, 20, max_i32(0, (int32_t)bf.width - 32), 8);
	const int32_t srw = rect_w(g_edit.scrubber_rect);
	const int32_t srh = rect_h(g_edit.scrubber_rect);
	const double dur = g_edit.av_plan.duration;
	if (dur <= 0.0 || srw <= 0)
	{
		return;
	}
	const int32_t in_x = g_edit.scrubber_rect.left +
	                     round_f64_i32(clamp_f64(g_edit.av_edits.start / dur, 0.0, 1.0) * srw);
	const double end_s = g_edit.av_edits.end > 0.0 ? g_edit.av_edits.end : dur;
	const int32_t out_x = g_edit.scrubber_rect.left + round_f64_i32(clamp_f64(end_s / dur, 0.0, 1.0) * srw);
	const int64_t pos_ticks = g_edit.scrubber_drag != 0 ? g_edit.media_drag_ticks : g_edit.media_position_ticks;
	const double pos_s = (double)pos_ticks / (double)IW3_TICKS_PER_SECOND;
	const int32_t now_x = g_edit.scrubber_rect.left + round_f64_i32(clamp_f64(pos_s / dur, 0.0, 1.0) * srw);

	const draw_color accent = iw3_theme_draw_color(IW3_ROLE_HIGHLIGHT);
	const draw_color text_clr = iw3_theme_draw_color(IW3_ROLE_WINDOW_TEXT);
	draw_list_fill_rect(p->rec, canvas_px(p, rect_xywh(g_edit.scrubber_rect.left, 7, srw, 4)), text_clr);
	if (g_edit.scrubber_drag == 1 || g_edit.scrubber_drag == 2)
	{
		const double start = g_edit.av_before_drag.trim_start;
		const double end = g_edit.av_before_drag.trim_end > 0.0 ? g_edit.av_before_drag.trim_end : dur;
		const int32_t x1 = g_edit.scrubber_rect.left + round_f64_i32(clamp_f64(start / dur, 0.0, 1.0) * srw);
		const int32_t x2 = g_edit.scrubber_rect.left + round_f64_i32(clamp_f64(end / dur, 0.0, 1.0) * srw);
		draw_list_fill_rect(p->rec, canvas_px(p, rect_xywh(x1, 7, x2 - x1, 4)), accent);
	}
	draw_list_fill_rect(p->rec, canvas_px(p, g_edit.scrubber_rect), iw3_theme_draw_color(IW3_ROLE_SHADOW));
	if (out_x > in_x)
	{
		draw_list_fill_rect(p->rec, canvas_px(p, rect_xywh(in_x, g_edit.scrubber_rect.top, out_x - in_x, srh)), accent);
	}
	draw_list_fill_rect(p->rec, canvas_px(p, rect_xywh(in_x - 7, g_edit.scrubber_rect.top - 5, 7, 18)), accent);
	draw_list_fill_rect(p->rec, canvas_px(p, rect_xywh(out_x, g_edit.scrubber_rect.top - 5, 7, 18)), accent);
	draw_list_fill_rect(p->rec, canvas_px(p, rect_xywh(now_x - 1, 3, 2, 32)), text_clr);

	char pbuf[48], dbuf[48], line[128];
	const dd_string pstr = iw3_format_trim_time(pos_s, dd_slice_of(pbuf, sizeof pbuf));
	const dd_string dstr = iw3_format_trim_time(dur, dd_slice_of(dbuf, sizeof dbuf));
	snprintf(line, sizeof line, "%.*s / %.*s", (int)pstr.len, (const char*)pstr.p, (int)dstr.len, (const char*)dstr.p);
	edit_draw_text(p, DRAW_TEXT_SINGLE_LINE_CENTRE, iw3_cs(line),
	               canvas_px(p, rect_xywh(g_edit.scrubber_rect.left, 34, srw, 24)), text_clr);
}

/* ---- Drag & Pointer Handling --------------------------------------------------------------------------------- */

static void edit_finish_drag(bool cancel)
{
	if (g_edit.is_av_mode)
	{
		if (g_edit.scrubber_drag == 0)
		{
			return;
		}
		const int32_t how = g_edit.scrubber_drag;
		g_edit.scrubber_drag = 0;
		if (cancel)
		{
			edit_apply_av_draft(g_edit.av_before_drag, false);
		}
		else
		{
			edit_push_av_undo(g_edit.av_before_drag);
		}
		if (how == 3 && !cancel)
		{
			g_edit.media_position_ticks = g_edit.media_drag_ticks;
		}
		if (ui_view_shown(&g_edit.block.view))
		{
			ui_update(&g_edit.block.view, ID_EDIT_SCRUBBER_CANVAS);
		}
		if (g_edit.player != NULL)
		{
			iw3_av_player_seek(g_edit.player, g_edit.media_position_ticks, false);
			if (g_edit.resume_after_drag)
			{
				iw3_av_player_play(g_edit.player);
			}
		}
		return;
	}

	if (g_edit.dragging_compare)
	{
		g_edit.dragging_compare = false;
		if (g_edit.holding_compare || cancel)
		{
			g_edit.comparison_pos = g_edit.before_compare_drag;
		}
		g_edit.holding_compare = false;
		if (ui_view_shown(&g_edit.block.view))
		{
			ui_update(&g_edit.block.view, ID_EDIT_CANVAS);
		}
		return;
	}
	if (g_edit.tone_handle >= 0)
	{
		g_edit.tone_handle = -1;
		if (cancel)
		{
			g_edit.edits = g_edit.before_tone;
			edit_populate_controls();
			if (ui_view_shown(&g_edit.block.view))
			{
				ui_update(&g_edit.block.view, ID_EDIT_CANVAS);
				ui_update(&g_edit.block.view, ID_EDIT_HISTOGRAM);
			}
		}
		else
		{
			edit_commit_photo_change(&g_edit.before_tone, 0);
		}
		return;
	}
	if (g_edit.crop_drag == IW3_CROP_HANDLE_NONE && g_edit.corner_drag < 0)
	{
		return;
	}
	if (cancel)
	{
		g_edit.edits = g_edit.before_drag;
	}
	else
	{
		iw3_edit_history_record(&g_edit.history, &g_edit.before_drag, &g_edit.edits, 0);
	}
	g_edit.crop_drag = IW3_CROP_HANDLE_NONE;
	g_edit.corner_drag = -1;
	edit_populate_controls();
	edit_set_status_for_photo();
	if (ui_view_shown(&g_edit.block.view))
	{
		ui_update(&g_edit.block.view, ID_EDIT_CANVAS);
	}
	iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);
}

/* ---- View Lifecycle & Callback ------------------------------------------------------------------------------- */

static void edit_activate(iw3_view_state* s, ld_size extent)
{
	(void)s;
	edit_ensure_init();
	g_edit.extent = extent;
	edit_populate_controls();
}

static void edit_deactivate(iw3_view_state* s)
{
	(void)s;
	g_edit.picker_token = 0;
	g_edit.pending_action = IW3_EDIT_SAVE_NONE;
	iw3_cancel_begin(&g_edit.metadata_cancel);
	if (g_edit.player != NULL)
	{
		iw3_av_player_destroy(g_edit.player);
		g_edit.player = NULL;
	}
	edit_release_tex(&g_edit.preview_texture);
	edit_release_tex(&g_edit.rendered_texture);
	edit_release_tex(&g_edit.video_texture);
}

static void edit_refresh(iw3_view_state* s)
{
	(void)s;
	if (ui_view_shown(&g_edit.block.view))
	{
		ui_update_view(&g_edit.block.view);
	}
}

static bool edit_can_exit(iw3_view_state* s)
{
	(void)s;
	if (g_edit.saving)
	{
		return false;
	}
	if (!iw3_edit_view_has_changes())
	{
		return true;
	}
	edit_ask_unsaved(IW3_EDIT_SAVE_EXIT);
	return false;
}

static bool edit_escape(iw3_view_state* s)
{
	(void)s;
	if (g_edit.dragging_compare || g_edit.crop_drag != IW3_CROP_HANDLE_NONE || g_edit.corner_drag >= 0 ||
	    g_edit.tone_handle >= 0 || g_edit.scrubber_drag != 0)
	{
		edit_finish_drag(true);
		return true;
	}
	if (g_edit.show_result && iw3_edit_view_can_view())
	{
		iw3_edit_view_toggle_preview();
		return true;
	}
	return false;
}

static void edit_exit(iw3_view_state* s)
{
	if (edit_can_exit(s))
	{
		iw3_view_state_set_view_mode(s, IW3_VIEW_TYPE_ITEMS);
	}
}

static dd_string edit_title(iw3_view_state* s)
{
	(void)s;
	iw3_text_copy(dd_slice_of(g_edit.title, sizeof g_edit.title),
	              g_edit.is_av_mode ? (g_edit.av_editing ? iw3_cs("Edit media") : iw3_cs("Play media"))
	                                : iw3_cs("Edit"));
	return iw3_cs(g_edit.title);
}

static dd_string edit_status(iw3_view_state* s)
{
	(void)s;
	return iw3_cs(g_edit.status);
}

static const iw3_view_bars* edit_bars(iw3_view_state* s)
{
	(void)s;
	static iw3_view_bars bars;
	if (iw3_frame_active_view() == IW3_VIEW_TYPE_MEDIA_EDIT || g_edit.is_av_mode)
	{
		static const iw3_bar_entry av_cmds[5] = {
			{IW3_CMD_PLAY, 0},         {IW3_CMD_EDIT_UNDO, 0}, {IW3_CMD_TASK_CANCEL, 0},
			{IW3_CMD_EDIT_SAVE_AS, 0}, {IW3_CMD_EDIT_SAVE, 0},
		};
		bars = iw3_task_view_bars((iw3_bar_entry_view){av_cmds, 5});
		return &bars;
	}
	static const iw3_bar_entry photo_cmds[] = {
		{IW3_CMD_EDIT_UNDO, 0},    {IW3_CMD_EDIT_REDO, 0},          {IW3_CMD_EDIT_COMPARE, 0},
		{IW3_CMD_EDIT_PREVIEW, 0}, {IW3_CMD_EDIT_SAVE_PREVIOUS, 0}, {IW3_CMD_EDIT_SAVE_NEXT, 0},
		{IW3_CMD_EDIT_SAVE_AS, 0}, {IW3_CMD_EDIT_SAVE, 0},          {IW3_CMD_EDIT_SAVE_CLOSE, 0},
	};
	bars = iw3_task_view_bars((iw3_bar_entry_view){photo_cmds, sizeof photo_cmds / sizeof photo_cmds[0]});
	return &bars;
}

static bool edit_key_down(iw3_view_state* s, uint16_t key, uint16_t mods)
{
	(void)s;
	const bool ctrl = (mods & UI_MOD_CTRL) != 0;
	const bool alt = (mods & UI_MOD_ALT) != 0;
	const bool shift = (mods & UI_MOD_SHIFT) != 0;

	if (key == UI_KEY_ESCAPE && (g_edit.dragging_compare || g_edit.crop_drag != IW3_CROP_HANDLE_NONE ||
	                             g_edit.corner_drag >= 0 || g_edit.tone_handle >= 0 || g_edit.scrubber_drag != 0))
	{
		edit_finish_drag(true);
		return true;
	}
	if (ctrl && !alt && key == 'Z')
	{
		if (shift && !g_edit.is_av_mode)
		{
			iw3_edit_view_redo();
		}
		else
		{
			iw3_edit_view_undo();
		}
		return true;
	}
	if (ctrl && !alt && !shift && key == 'Y' && !g_edit.is_av_mode)
	{
		iw3_edit_view_redo();
		return true;
	}
	if (ctrl && !alt && key == 'S')
	{
		if (shift)
		{
			iw3_edit_view_save_as();
		}
		else
		{
			iw3_edit_view_save_current();
		}
		return true;
	}
	if (alt && !ctrl && !shift)
	{
		if (key == UI_KEY_ENTER)
		{
			iw3_edit_view_save_current();
			return true;
		}
		if ((key == UI_KEY_LEFT || key == UI_KEY_RIGHT) && iw3_edit_view_can_step())
		{
			iw3_edit_view_save_and_next(key == UI_KEY_RIGHT);
			return true;
		}
	}
	if (g_edit.is_av_mode)
	{
		if (!ctrl && !alt && !shift && key == UI_KEY_SPACE)
		{
			iw3_edit_view_toggle_play();
			return true;
		}
		if (!ctrl && !alt && !shift && key == UI_KEY_F1 + 6 && iw3_edit_view_can_mute())
		{
			iw3_edit_view_toggle_mute();
			return true;
		}
		if (g_edit.av_editing && !ctrl && !alt && !shift && (key == 'I' || key == 'O'))
		{
			if (key == 'I')
			{
				iw3_edit_view_trim_start_here();
			}
			else
			{
				iw3_edit_view_trim_end_here();
			}
			return true;
		}
		const bool back = (key == UI_KEY_LEFT || key == UI_KEY_COMMA);
		if ((back || key == UI_KEY_RIGHT || key == UI_KEY_PERIOD) && !ctrl && !alt && !shift && g_edit.player != NULL)
		{
			const int64_t step = (int64_t)5 * IW3_TICKS_PER_SECOND;
			const int64_t dur = g_edit.av_editing
			                        ? (int64_t)llround(g_edit.av_plan.duration * (double)IW3_TICKS_PER_SECOND)
			                        : g_edit.playback.duration;
			const int64_t pos = g_edit.av_editing ? g_edit.media_position_ticks : g_edit.playback.position;
			const int64_t target = back ? (pos > step ? pos - step : 0) : (pos + step < dur ? pos + step : dur);
			g_edit.media_position_ticks = target;
			iw3_av_player_seek(g_edit.player, target, false);
			return true;
		}
		return false;
	}

	if (!ctrl && !alt && !shift && (key == UI_KEY_LEFT || key == UI_KEY_RIGHT))
	{
		return iw3_edit_view_step(key == UI_KEY_RIGHT);
	}
	return false;
}

static bool edit_strip_rail_pointer(const ui_input* in, int32_t px, int32_t py)
{
	const size_t capacity = edit_strip_capacity();
	const ld_rect thumb = edit_strip_thumb(capacity);
	const bool over_resize = g_edit.targets.count > 1 && rect_h(g_edit.strip_bounds) > 0 &&
	                         abs(py - g_edit.photo_bounds.bottom) <= 5 && px >= 0 && px < g_edit.photo_bounds.right;
	const bool over_scroll = rect_w(thumb) > 0 && recti_contains(g_edit.strip_track, px, py);
	if (in->kind == UI_IN_POINTER_MOVE || in->kind == UI_IN_POINTER_LEAVE)
	{
		const bool inside = in->kind != UI_IN_POINTER_LEAVE;
		if (g_edit.strip_resize_hot != (inside && over_resize) || g_edit.strip_scroll_hot != (inside && over_scroll))
		{
			g_edit.strip_resize_hot = inside && over_resize;
			g_edit.strip_scroll_hot = inside && over_scroll;
			ui_update(&g_edit.block.view, ID_EDIT_CANVAS);
		}
		g_edit.block.canvas.cursor = g_edit.strip_resize_hot || g_edit.strip_resizing ? UI_CURSOR_SIZE_V
		                                                                              : UI_CURSOR_ARROW;
	}
	if (in->kind == UI_IN_POINTER_DOWN && in->button == UI_POINTER_LEFT)
	{
		if (over_resize)
		{
			g_edit.strip_resizing = true;
			g_edit.strip_grab = py - g_edit.photo_bounds.bottom;
			ui_update(&g_edit.block.view, ID_EDIT_CANVAS);
			return true;
		}
		if (over_scroll)
		{
			g_edit.strip_scrolling = true;
			g_edit.strip_grab = recti_contains(thumb, px, py) ? px - thumb.left : rect_w(thumb) / 2;
		}
	}
	if (!g_edit.strip_resizing && !g_edit.strip_scrolling)
	{
		return false;
	}
	if (in->kind == UI_IN_POINTER_UP || in->kind == UI_IN_CAPTURE_LOST)
	{
		g_edit.strip_resizing = false;
		g_edit.strip_scrolling = false;
	}
	else if (in->kind == UI_IN_POINTER_DOWN || in->kind == UI_IN_POINTER_MOVE)
	{
		if (g_edit.strip_resizing)
		{
			const int32_t height = (int32_t)g_edit.block.canvas.control.bounds.height;
			g_edit.strip_height = clamp_i32(height - py + g_edit.strip_grab, IW3_EDIT_STRIP_MIN_H,
			                                IW3_EDIT_STRIP_MAX_H);
		}
		else
		{
			const int32_t travel = rect_w(g_edit.strip_track) - rect_w(thumb);
			if (travel > 0 && capacity < g_edit.targets.count)
			{
				const size_t last = g_edit.targets.count - capacity;
				const int32_t pos = clamp_i32(px - g_edit.strip_track.left - g_edit.strip_grab, 0, travel);
				g_edit.strip_first = (size_t)(((uint64_t)pos * last + (uint64_t)travel / 2u) / (uint64_t)travel);
			}
		}
	}
	ui_update(&g_edit.block.view, ID_EDIT_CANVAS);
	return true;
}

static bool edit_photo_canvas_pointer(const ui_input* in)
{
	const int32_t px = (int32_t)in->at.x;
	const int32_t py = (int32_t)in->at.y;

	if (edit_strip_rail_pointer(in, px, py))
	{
		return true;
	}
	if (in->kind == UI_IN_WHEEL &&
	    (recti_contains(g_edit.strip_bounds, px, py) || recti_contains(g_edit.strip_track, px, py)))
	{
		const size_t count = edit_strip_capacity();
		const size_t last = g_edit.targets.count > count ? g_edit.targets.count - count : 0;
		if (in->delta.y < 0.0f && g_edit.strip_first > 0)
		{
			--g_edit.strip_first;
			if (ui_view_shown(&g_edit.block.view))
			{
				ui_update(&g_edit.block.view, ID_EDIT_CANVAS);
			}
		}
		else if (in->delta.y > 0.0f && g_edit.strip_first < last)
		{
			++g_edit.strip_first;
			if (ui_view_shown(&g_edit.block.view))
			{
				ui_update(&g_edit.block.view, ID_EDIT_CANVAS);
			}
		}
		return true;
	}
	if (in->kind == UI_IN_POINTER_DOWN && in->button == UI_POINTER_LEFT)
	{
		if (!iw3_edit_view_previewing() && iw3_edit_view_can_view() &&
		    (recti_contains(g_edit.compare_handle_bounds, px, py) ||
		     (g_edit.comparing && recti_contains(g_edit.photo_bounds, px, py))))
		{
			g_edit.before_compare_drag = g_edit.comparison_pos;
			g_edit.dragging_compare = true;
			g_edit.holding_compare = !g_edit.comparing;
			return true;
		}
		if (recti_contains(g_edit.strip_bounds, px, py) && !g_edit.loading && !g_edit.saving)
		{
			const int32_t step = IW3_EDIT_STRIP_TILE + 4;
			const int32_t off = px - g_edit.strip_bounds.left;
			if (off >= 0 && (off % step) < IW3_EDIT_STRIP_TILE)
			{
				const size_t idx = g_edit.strip_first + (size_t)(off / step);
				if (idx < g_edit.targets.count && idx != g_edit.index)
				{
					const dd_string* p = (const dd_string*)iw3_array_at(&g_edit.targets, idx);
					iw3_item tmp;
					memset(&tmp, 0, sizeof tmp);
					tmp.path = *p;
					iw3_edit_view_select_item(&tmp);
				}
			}
			return true;
		}
		const int32_t ibw = rect_w(g_edit.image_bounds);
		const int32_t ibh = rect_h(g_edit.image_bounds);
		if (!g_edit.loading && !g_edit.saving && !g_edit.show_result && ibw > 1 && ibh > 1 &&
		    edit_valid_image(g_edit.source))
		{
			if (g_edit.perspective_handles)
			{
				const iw3_quad q = g_edit.edits.has_perspective ? g_edit.edits.perspective : iw3_quad_whole_picture;
				for (int32_t i = 0; i < 4; ++i)
				{
					const int32_t cx = g_edit.image_bounds.left + round_f64_i32(q.corners[i].x * (double)(ibw - 1));
					const int32_t cy = g_edit.image_bounds.top + round_f64_i32(q.corners[i].y * (double)(ibh - 1));
					if (abs(px - cx) <= 9 && abs(py - cy) <= 9)
					{
						g_edit.corner_drag = i;
						g_edit.before_drag = g_edit.edits;
						g_edit.drag_start = (ld_point){px, py};
						return true;
					}
				}
			}
			else
			{
				const iw3_crop_handle h = iw3_crop_handle_at(edit_displayed_crop(), (ld_point){px, py}, 8);
				if (h != IW3_CROP_HANDLE_NONE)
				{
					g_edit.crop_drag = h;
					g_edit.before_drag = g_edit.edits;
					g_edit.drag_start = (ld_point){px, py};
					g_edit.drag_crop = iw3_effective_crop(edit_original_size(), &g_edit.edits);
					return true;
				}
			}
		}
	}
	if (in->kind == UI_IN_POINTER_MOVE)
	{
		const int32_t pbw = rect_w(g_edit.photo_bounds);
		if (g_edit.dragging_compare && pbw > 0)
		{
			g_edit.comparison_pos = clamp_f64((double)px / (double)pbw, 0.02, 0.98);
			if (ui_view_shown(&g_edit.block.view))
			{
				ui_update(&g_edit.block.view, ID_EDIT_CANVAS);
			}
			return true;
		}
		const int32_t ibw = rect_w(g_edit.image_bounds);
		const int32_t ibh = rect_h(g_edit.image_bounds);
		if (g_edit.corner_drag >= 0 && ibw > 1 && ibh > 1)
		{
			iw3_quad q = g_edit.edits.has_perspective ? g_edit.edits.perspective : iw3_quad_whole_picture;
			q.corners[g_edit.corner_drag].x = clamp_f64((double)(px - g_edit.image_bounds.left) / (double)(ibw - 1),
			                                            0.0, 1.0);
			q.corners[g_edit.corner_drag].y = clamp_f64((double)(py - g_edit.image_bounds.top) / (double)(ibh - 1), 0.0,
			                                            1.0);
			if (iw3_quad_valid(q) && iw3_perspective_size(edit_original_size(), q).width >= 2)
			{
				g_edit.edits.has_perspective = true;
				g_edit.edits.perspective = q;
				g_edit.edits.perspective_horizontal = 0;
				g_edit.edits.perspective_vertical = 0;
				g_edit.edits.crop = (ld_rect){0, 0, 0, 0};
				edit_populate_controls();
				if (ui_view_shown(&g_edit.block.view))
				{
					ui_update(&g_edit.block.view, ID_EDIT_CANVAS);
				}
			}
			return true;
		}
		if (g_edit.crop_drag != IW3_CROP_HANDLE_NONE && ibw > 0 && ibh > 0)
		{
			const ld_size sz = iw3_transformed_size(edit_original_size(), &g_edit.edits);
			const ld_point delta = {round_f64_i32((double)(px - g_edit.drag_start.x) * (double)sz.width / (double)ibw),
			                        round_f64_i32((double)(py - g_edit.drag_start.y) * (double)sz.height /
			                                      (double)ibh)};
			g_edit.edits.crop = iw3_drag_crop(g_edit.drag_crop, iw3_crop_bounds(edit_original_size(), &g_edit.edits),
			                                  g_edit.crop_drag, delta);
			edit_set_status_for_photo();
			if (ui_view_shown(&g_edit.block.view))
			{
				ui_update(&g_edit.block.view, ID_EDIT_CANVAS);
			}
			return true;
		}
	}
	if (in->kind == UI_IN_POINTER_UP &&
	    (g_edit.dragging_compare || g_edit.crop_drag != IW3_CROP_HANDLE_NONE || g_edit.corner_drag >= 0))
	{
		edit_finish_drag(false);
		return true;
	}
	return false;
}

static uint32_t edit_view_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply)
{
	(void)app;
	if (iw3_frame_task_event(view, e, IW3_VIEW_TYPE_EDIT))
	{
		return UI_DONE;
	}

	switch (e->type)
	{
	case UI_EV_OPENED: edit_populate_controls(); return UI_DONE;

	case UI_EV_RESIZED:
		g_edit.extent.width = (int32_t)e->in.size.width;
		g_edit.extent.height = (int32_t)e->in.size.height;
		return UI_DONE;

	case UI_EV_POSTED:
		if (g_edit.picker_token != 0 && e->in.posted.token == g_edit.picker_token)
		{
			if (e->in.posted.generation != view->generation)
			{
				return UI_DONE;
			}
			/* Only a current dialog answer consumes the pending action. */
			g_edit.picker_token = 0;
			const bool current = edit_pending_action_current();
			const iw3_edit_save_action action = g_edit.pending_action;
			g_edit.pending_action = IW3_EDIT_SAVE_NONE;
			const dd_string chosen = iw3_single_picker_path(e->in.posted.payload);
			if (chosen.len > 0 && current)
			{
				if (g_edit.is_av_mode)
				{
					edit_start_media_save(chosen, false, action);
				}
				else
				{
					char loss_buf[256];
					const dd_string loss = iw3_edit_save_loss(g_edit.source_hdr, g_edit.source_gain_map,
					                                          g_edit.source_bit_depth, chosen,
					                                          dd_slice_of(loss_buf, sizeof loss_buf));
					if (loss.len > 0)
					{
						iw3_text_copy(dd_slice_of(g_edit.pending_dst_path, sizeof g_edit.pending_dst_path), chosen);
						g_edit.pending_action = action;
						if (iw3_dialog_confirm(IW3_ICON_SAVE, iw3_cs("Save as"), loss, iw3_cs("Save"),
						                       edit_on_loss_confirm, NULL) != DD_OK)
						{
							g_edit.pending_action = IW3_EDIT_SAVE_NONE;
							edit_set_status(iw3_cs("Could not show the format confirmation. Nothing was saved."));
						}
					}
					else
					{
						edit_start_photo_save(chosen, false, action);
					}
				}
			}
			return UI_DONE;
		}
		break;

	case UI_EV_PAINT:
		if (e->id == ID_EDIT_CANVAS)
		{
			edit_paint_photo_canvas(&e->in.paint);
			return UI_DONE;
		}
		if (e->id == ID_EDIT_HISTOGRAM)
		{
			edit_paint_histogram(&e->in.paint);
			return UI_DONE;
		}
		if (e->id == ID_EDIT_MEDIA_CANVAS)
		{
			edit_paint_media_canvas(&e->in.paint);
			return UI_DONE;
		}
		if (e->id == ID_EDIT_SCRUBBER_CANVAS)
		{
			edit_paint_scrubber(&e->in.paint);
			return UI_DONE;
		}
		break;

	case UI_EV_POINTER:
	{
		const ui_input* in = &e->in.input;
		const int32_t px = (int32_t)in->at.x;

		if (e->id == ID_EDIT_CANVAS && !g_edit.is_av_mode)
		{
			if (edit_photo_canvas_pointer(in))
			{
				return UI_DONE;
			}
		}

		if (e->id == ID_EDIT_HISTOGRAM && iw3_edit_view_is_photo())
		{
			const int32_t pad = IW3_EDIT_HISTOGRAM_PAD;
			const int32_t width = max_i32(1, (int32_t)g_edit.block.histogram_canvas.control.bounds.width - pad * 2);
			const double pos = (double)(px - pad) / (double)width;
			int32_t* vals[3] = {&g_edit.edits.darks, &g_edit.edits.midtones, &g_edit.edits.lights};

			if (in->kind == UI_IN_POINTER_DOWN && in->button == UI_POINTER_LEFT)
			{
				int32_t best = 0;
				for (int32_t i = 1; i < 3; ++i)
				{
					if (fabs(pos - iw3_edit_tone_handle_position(i, *vals[i])) <
					    fabs(pos - iw3_edit_tone_handle_position(best, *vals[best])))
					{
						best = i;
					}
				}
				g_edit.tone_handle = best;
				g_edit.before_tone = g_edit.edits;
				if (in->clicks >= 2)
				{
					*vals[best] = 0;
					g_edit.tone_handle = -1;
					edit_commit_photo_change(&g_edit.before_tone, 0);
				}
				return UI_DONE;
			}
			if (in->kind == UI_IN_POINTER_MOVE && g_edit.tone_handle >= 0 && g_edit.tone_handle < 3)
			{
				*vals[g_edit.tone_handle] = iw3_edit_tone_handle_value(g_edit.tone_handle, pos);
				edit_populate_controls();
				ui_update(&g_edit.block.view, ID_EDIT_CANVAS);
				ui_update(&g_edit.block.view, ID_EDIT_HISTOGRAM);
				return UI_DONE;
			}
			if (in->kind == UI_IN_POINTER_UP && g_edit.tone_handle >= 0)
			{
				g_edit.tone_handle = -1;
				edit_commit_photo_change(&g_edit.before_tone, 0);
				return UI_DONE;
			}
		}

		const int32_t srw = rect_w(g_edit.scrubber_rect);
		if (e->id == ID_EDIT_SCRUBBER_CANVAS && iw3_edit_view_edits_av() && g_edit.av_plan.duration > 0.0 && srw > 0)
		{
			const double dur = g_edit.av_plan.duration;
			const bool down = in->kind == UI_IN_POINTER_DOWN && in->button == UI_POINTER_LEFT;
			if (down)
			{
				const int32_t sx = g_edit.scrubber_rect.left + round_f64_i32((g_edit.av_edits.start / dur) * srw);
				const double end_s = g_edit.av_edits.end > 0.0 ? g_edit.av_edits.end : dur;
				const int32_t ex = g_edit.scrubber_rect.left + round_f64_i32((end_s / dur) * srw);
				const bool left = px >= sx - 8 && px <= sx + 3 && px <= (sx + ex) / 2;
				g_edit.scrubber_drag = left ? 1 : (px >= ex - 3 && px <= ex + 8) ? 2 : 3;
				g_edit.scrubber_grab = in->at.x;
				g_edit.av_before_drag = edit_av_snapshot();
				g_edit.resume_after_drag = g_edit.playback.state == IW3_PLAYBACK_PLAYING;
				if (g_edit.player != NULL)
				{
					iw3_av_player_pause(g_edit.player);
				}
			}
			if ((down || in->kind == UI_IN_POINTER_MOVE) && g_edit.scrubber_drag != 0)
			{
				const double delta = (double)(in->at.x - g_edit.scrubber_grab) * dur / (double)srw;
				const double start = g_edit.av_before_drag.trim_start;
				const double end = g_edit.av_before_drag.trim_end > 0.0 ? g_edit.av_before_drag.trim_end : dur;
				double pos_s = clamp_f64(((double)in->at.x - g_edit.scrubber_rect.left) / srw, 0.0, 1.0) * dur;
				if (g_edit.scrubber_drag == 1)
				{
					pos_s = clamp_f64(start + delta, 0.0, fmax(start, end - 0.01));
					iw3_edit_view_trim(pos_s, g_edit.av_before_drag.trim_end);
				}
				else if (g_edit.scrubber_drag == 2)
				{
					pos_s = clamp_f64(end + delta, fmin(end, start + 0.01), dur);
					iw3_edit_view_trim(start, pos_s >= dur ? 0.0 : pos_s);
				}
				g_edit.media_drag_ticks = (int64_t)llround(pos_s * (double)IW3_TICKS_PER_SECOND);
				if (g_edit.player != NULL)
				{
					iw3_av_player_seek(g_edit.player, g_edit.media_drag_ticks, true);
				}
				ui_update(&g_edit.block.view, ID_EDIT_SCRUBBER_CANVAS);
				return UI_DONE;
			}
			if ((in->kind == UI_IN_POINTER_UP || in->kind == UI_IN_CAPTURE_LOST) && g_edit.scrubber_drag != 0)
			{
				edit_finish_drag(in->kind == UI_IN_CAPTURE_LOST);
				return UI_DONE;
			}
		}
		break;
	}

	case UI_EV_CHANGE:
	case UI_EV_COMMIT:
	{
		iw3_edit_slider_desc sliders[12];
		edit_get_sliders(sliders);
		for (int32_t i = 0; i < 12; ++i)
		{
			if (e->id == sliders[i].slider_id || e->id == sliders[i].edit_id)
			{
				const iw3_image_edits prev = g_edit.edits;
				if (e->id == sliders[i].slider_id)
				{
					*sliders[i].val = clamp_i32((int32_t)llround(e->in.number), sliders[i].min_val, sliders[i].max_val);
				}
				else
				{
					const double parsed = txt_to_double(e->in.text);
					const double units = sliders[i].is_tenths ? parsed * 10.0 : parsed;
					*sliders[i].val = clamp_i32(round_f64_i32(units), sliders[i].min_val, sliders[i].max_val);
				}
				if (e->id == ID_EDIT_PERSP_H_SLIDER || e->id == ID_EDIT_PERSP_H_EDIT ||
				    e->id == ID_EDIT_PERSP_V_SLIDER || e->id == ID_EDIT_PERSP_V_EDIT)
				{
					const int32_t hor = g_edit.edits.perspective_horizontal;
					const int32_t vert = g_edit.edits.perspective_vertical;
					if (hor == 0 && vert == 0)
					{
						g_edit.edits.has_perspective = false;
					}
					else
					{
						const double h_top = vert > 0 ? (double)abs(vert) / 200.0 : 0.0;
						const double h_bot = vert < 0 ? (double)abs(vert) / 200.0 : 0.0;
						const double v_left = hor > 0 ? (double)abs(hor) / 200.0 : 0.0;
						const double v_right = hor < 0 ? (double)abs(hor) / 200.0 : 0.0;
						g_edit.edits.has_perspective = true;
						g_edit.edits.perspective = (iw3_quad){{{h_top, v_left},
						                                       {1.0 - h_top, v_right},
						                                       {1.0 - h_bot, 1.0 - v_right},
						                                       {h_bot, 1.0 - v_left}}};
					}
					g_edit.edits.crop = (ld_rect){0, 0, 0, 0};
					g_edit.perspective_handles = false;
				}
				edit_commit_photo_change(&prev, (int32_t)sliders[i].slider_id);
				return UI_DONE;
			}
		}

		if (e->id == ID_EDIT_JPEG_QUALITY || e->id == ID_EDIT_JPEG_QUALITY_NUMBER)
		{
			g_edit.jpeg_quality = clamp_i32((int32_t)e->in.number, 1, 100);
			edit_sync_quality(ID_EDIT_JPEG_QUALITY, ID_EDIT_JPEG_QUALITY_NUMBER, &g_edit.block.jpeg_quality_slider,
			                  &g_edit.block.jpeg_quality_number, g_edit.jpeg_quality);
			edit_persist_options();
			return UI_DONE;
		}
		if (e->id == ID_EDIT_WEBP_QUALITY || e->id == ID_EDIT_WEBP_QUALITY_NUMBER)
		{
			g_edit.webp_quality = clamp_i32((int32_t)e->in.number, 1, 100);
			edit_sync_quality(ID_EDIT_WEBP_QUALITY, ID_EDIT_WEBP_QUALITY_NUMBER, &g_edit.block.webp_quality_slider,
			                  &g_edit.block.webp_quality_number, g_edit.webp_quality);
			edit_persist_options();
			return UI_DONE;
		}
		if (e->id == ID_EDIT_JXL_QUALITY || e->id == ID_EDIT_JXL_QUALITY_NUMBER)
		{
			g_edit.jxl_quality = clamp_i32((int32_t)e->in.number, 1, 100);
			edit_sync_quality(ID_EDIT_JXL_QUALITY, ID_EDIT_JXL_QUALITY_NUMBER, &g_edit.block.jxl_quality_slider,
			                  &g_edit.block.jxl_quality_number, g_edit.jxl_quality);
			edit_persist_options();
			return UI_DONE;
		}
		if (e->id == ID_EDIT_AVIF_QUALITY || e->id == ID_EDIT_AVIF_QUALITY_NUMBER)
		{
			g_edit.avif_quality = clamp_i32((int32_t)e->in.number, 1, 100);
			edit_sync_quality(ID_EDIT_AVIF_QUALITY, ID_EDIT_AVIF_QUALITY_NUMBER, &g_edit.block.avif_quality_slider,
			                  &g_edit.block.avif_quality_number, g_edit.avif_quality);
			edit_persist_options();
			return UI_DONE;
		}
		if (e->id == ID_EDIT_MEDIA_SEEK_SLIDER && g_edit.player != NULL && g_edit.playback.duration > 0)
		{
			const int64_t t = iw3_av_seek_position((int32_t)e->in.number, g_edit.playback.duration);
			iw3_av_player_seek(g_edit.player, t, e->type == UI_EV_CHANGE);
			return UI_DONE;
		}
		if (e->id == ID_EDIT_MEDIA_VOLUME_SLIDER && g_edit.player != NULL)
		{
			const int32_t v = clamp_i32((int32_t)e->in.number, 0, 100);
			if (v > 0)
			{
				g_edit.unmuted_volume = v;
			}
			iw3_av_player_volume(g_edit.player, g_edit.av_edits.remove_audio ? 0.0f : (float)v / 100.0f);
			iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);
			return UI_DONE;
		}
		break;
	}

	case UI_EV_TOGGLE:
		if (e->id == ID_EDIT_REMOVE_SOUND && iw3_edit_view_edits_av())
		{
			iw3_av_draft_snapshot next = edit_av_snapshot();
			next.remove_sound = (e->in.value != 0);
			edit_apply_av_draft(next, true);
			return UI_DONE;
		}
		if (e->id == ID_EDIT_INDEX_FIRST_CHECK)
		{
			if (g_edit.media_index_first != (e->in.value != 0))
			{
				++g_edit.av_revision;
			}
			g_edit.media_index_first = (e->in.value != 0);
			edit_persist_options();
			return UI_DONE;
		}
		if (e->id == ID_EDIT_REPAIR_CHECK)
		{
			if (g_edit.media_repair != (e->in.value != 0))
			{
				++g_edit.av_revision;
			}
			g_edit.media_repair = (e->in.value != 0);
			edit_persist_options();
			iw3_frame_invalidate_view(IW3_VIEW_INVALID_COMMAND_STATE);
			return UI_DONE;
		}
		if (e->id == ID_EDIT_WEBP_LOSSLESS)
		{
			g_edit.webp_lossless = (e->in.value != 0);
			edit_persist_options();
			edit_update_panel_visibility();
			return UI_DONE;
		}
		if (e->id == ID_EDIT_JXL_LOSSLESS)
		{
			g_edit.jxl_lossless = (e->in.value != 0);
			edit_persist_options();
			edit_update_panel_visibility();
			return UI_DONE;
		}
		if (e->id == ID_EDIT_AVIF_LOSSLESS)
		{
			g_edit.avif_lossless = (e->in.value != 0);
			edit_persist_options();
			edit_update_panel_visibility();
			return UI_DONE;
		}
		break;

	case UI_EV_PRESS:
		switch (e->id)
		{
		case ID_EDIT_ROTATE_LEFT:
		case ID_EDIT_TURN_LEFT: iw3_edit_view_rotate_anticlockwise(); return UI_DONE;
		case ID_EDIT_ROTATE_RIGHT:
		case ID_EDIT_TURN_RIGHT: iw3_edit_view_rotate_clockwise(); return UI_DONE;
		case ID_EDIT_AUTO_STRAIGHTEN: iw3_edit_view_auto_straighten(); return UI_DONE;
		case ID_EDIT_AUTO_DOCUMENT: iw3_edit_view_auto_document(); return UI_DONE;
		case ID_EDIT_PERSPECTIVE_BTN:
			g_edit.comparing = false;
			g_edit.perspective_handles = true;
			g_edit.show_result = false;
			edit_set_status(iw3_cs(
				"Drag the four corners on the original photo, clockwise from top-left. Preview shows the corrected result."));
			edit_update_panel_visibility();
			ui_update(&g_edit.block.view, ID_EDIT_CANVAS);
			return UI_DONE;
		case ID_EDIT_CROP_BTN:
			g_edit.comparing = false;
			g_edit.perspective_handles = false;
			g_edit.show_result = false;
			edit_set_status(iw3_cs(
				"Drag an edge or corner to crop; drag inside to move the crop. Preview shows the saved result."));
			edit_update_panel_visibility();
			ui_update(&g_edit.block.view, ID_EDIT_CANVAS);
			return UI_DONE;
		case ID_EDIT_RESET_CROP_BTN:
		{
			const iw3_image_edits prev = g_edit.edits;
			g_edit.edits.crop = (ld_rect){0, 0, 0, 0};
			edit_commit_photo_change(&prev, 0);
			return UI_DONE;
		}
		case ID_EDIT_RESET_GEO_BTN:
		case ID_EDIT_TURN_RESET: iw3_edit_view_rotate_reset(); return UI_DONE;
		case ID_EDIT_AUTO_COLOR: iw3_edit_view_auto_color(); return UI_DONE;
		case ID_EDIT_RESET_COLOR: iw3_edit_view_color_reset(); return UI_DONE;
		case ID_EDIT_TRIM_START: iw3_edit_view_trim_start_here(); return UI_DONE;
		case ID_EDIT_TRIM_END: iw3_edit_view_trim_end_here(); return UI_DONE;
		case ID_EDIT_TRIM_RESET: iw3_edit_view_trim_clear(); return UI_DONE;
		case ID_EDIT_MEDIA_PLAY_BTN:
			if (g_edit.player != NULL)
			{
				iw3_av_player_play(g_edit.player);
			}
			return UI_DONE;
		case ID_EDIT_MEDIA_PAUSE_BTN:
			if (g_edit.player != NULL)
			{
				iw3_av_player_pause(g_edit.player);
			}
			return UI_DONE;
		case ID_EDIT_MEDIA_STOP_BTN:
			if (g_edit.player != NULL)
			{
				iw3_av_player_stop(g_edit.player);
			}
			return UI_DONE;
		default: break;
		}
		break;

	case UI_Q_TOOLTIP:
		if (e->id == ID_EDIT_PERSPECTIVE_BTN)
		{
			ui_reply_text(reply, iw3_cs("Corners"));
			return UI_ANSWERED;
		}
		if (e->id == ID_EDIT_CROP_BTN)
		{
			ui_reply_text(reply, iw3_cs("Crop"));
			return UI_ANSWERED;
		}
		if (e->id == ID_EDIT_CANVAS && !iw3_edit_view_previewing() && iw3_edit_view_can_view() &&
		    recti_contains(g_edit.compare_handle_bounds, (int32_t)g_edit.block.canvas.pointer.x,
		                   (int32_t)g_edit.block.canvas.pointer.y))
		{
			ui_reply_text(reply, iw3_cs("Compare"));
			ui_reply_detail(reply, iw3_cs("Drag to compare the original and the edited photo."));
			return UI_ANSWERED;
		}
		break;

	case UI_Q_SNAPSHOT:
		if (e->id == ID_EDIT_CANVAS || e->id == ID_EDIT_MEDIA_CANVAS)
		{
			ui_access_node node;
			memset(&node, 0, sizeof node);
			node.key = 1;
			node.name = g_edit.is_av_mode ? iw3_cs("Edit media") : iw3_cs("Edit");
			node.bounds = (ld_rectf){0.0f, 0.0f, g_edit.block.canvas.control.bounds.width,
			                         g_edit.block.canvas.control.bounds.height};
			node.role = UI_ROLE_IMAGE;
			node.parent = UINT32_MAX;
			ui_reply_node(reply, &node);
			return UI_ANSWERED;
		}
		if (e->id == ID_EDIT_HISTOGRAM)
		{
			ui_access_node node;
			memset(&node, 0, sizeof node);
			node.key = 2;
			node.name = iw3_cs("Histogram");
			node.bounds = (ld_rectf){0.0f, 0.0f, g_edit.block.histogram_canvas.control.bounds.width,
			                         g_edit.block.histogram_canvas.control.bounds.height};
			node.role = UI_ROLE_CHART;
			node.parent = UINT32_MAX;
			ui_reply_node(reply, &node);
			return UI_ANSWERED;
		}
		break;

	default: break;
	}

	/* Commands, keys and the questions about them go to the frame, as from every other view. */
	return iw3_frame_common_event(view, e, reply);
}

/* ---- View Definition ----------------------------------------------------------------------------------------- */

static const ui_def edit_view_def[] = {
	{.kind = UI_SPLIT,
     .children = 2,
     .id = ID_EDIT_SPLIT,
     .state = offsetof(iw3_edit_view_block, split),
     .style = UI_SPLIT_ROW,
     .flags = UI_SPLIT_RATIO,
     .min = 260.0},
	{.kind = UI_SWITCH, .id = ID_EDIT_MAIN_SWITCH, .children = 2, .state = offsetof(iw3_edit_view_block, main_switch)},
	{.kind = UI_CANVAS,
     .id = ID_EDIT_CANVAS,
     .grow = 1,
     .state = offsetof(iw3_edit_view_block, canvas),
     .flags = UI_FOCUSABLE},
	{.kind = UI_COLUMN,
     .id = ID_EDIT_MEDIA_GROUP,
     .children = 2,
     .grow = 1,
     .state = offsetof(iw3_edit_view_block, media_group)},
	{.kind = UI_CANVAS,
     .id = ID_EDIT_MEDIA_CANVAS,
     .grow = 1,
     .state = offsetof(iw3_edit_view_block, media_canvas),
     .flags = UI_FOCUSABLE},
	{.kind = UI_CANVAS,
     .id = ID_EDIT_SCRUBBER_CANVAS,
     .height = IW3_EDIT_SCRUBBER_HEIGHT,
     .state = offsetof(iw3_edit_view_block, scrubber_canvas)},
	{.kind = UI_SCROLL,
     .id = ID_EDIT_PANEL_SCROLL,
     .children = 1,
     .state = offsetof(iw3_edit_view_block, panel_scroll),
     .style = UI_SCROLL_VERTICAL},
	{.kind = UI_COLUMN, .children = 11, .pad = 12, .gap = IW3_GAP_CONTROL},
	{.kind = UI_COLUMN,
     .children = 2,
     .pad = 8,
     .gap = IW3_GAP_CONTROL,
     .flags = UI_PANEL,
     .state = offsetof(iw3_edit_view_block, header)},
	{.kind = UI_ROW, .children = 2, .gap = 8},
	{.kind = UI_CANVAS,
     .id = ID_EDIT_CARD_ICON,
     .width = 36,
     .height = 36,
     .icon = IW3_ICON_EDIT,
     .state = offsetof(iw3_edit_view_block, info_icon)},
	{.kind = UI_LABEL,
     .id = ID_EDIT_CARD_TITLE,
     .grow = 1,
     .style = UI_TEXT_HEADING,
     .flags = UI_WRAP,
     .state = offsetof(iw3_edit_view_block, card_title),
     .buffer = offsetof(iw3_edit_view_block, card_title_buf),
     .capacity = (uint32_t)sizeof(((iw3_edit_view_block*)0)->card_title_buf)},
	{.kind = UI_LABEL,
     .id = ID_EDIT_CARD_DESC,
     .state = offsetof(iw3_edit_view_block, card_desc),
     .buffer = offsetof(iw3_edit_view_block, card_desc_buf),
     .capacity = (uint32_t)sizeof(((iw3_edit_view_block*)0)->card_desc_buf),
     .flags = UI_WRAP},

	/* Photo Straighten */
	{.kind = UI_COLUMN,
     .id = ID_EDIT_GEO_GROUP,
     .children = 7,
     .gap = IW3_GAP_COMPACT,
     .state = offsetof(iw3_edit_view_block, geo_group)},
	{.kind = UI_LABEL,
     .text = DD_STR("Straighten"),
     .icon = IW3_ICON_ROTATE_CLOCKWISE,
     .style = UI_TEXT_HEADING,
     .state = (uint32_t)offsetof(iw3_edit_view_block, static_labels[0])},
	{.kind = UI_ROW, .children = 2, .gap = 6, .flags = UI_WRAP},
	{.kind = UI_LABEL,
     .width = 128,
     .text = DD_STR("Angle"),
     .state = (uint32_t)offsetof(iw3_edit_view_block, static_labels[1])},
	{.kind = UI_ROW, .children = 2, .gap = 6, .grow = 1},
	{.kind = UI_SLIDER,
     .id = ID_EDIT_STRAIGHTEN_SLIDER,
     .text = DD_STR("Angle"),
     .width = 48,
     .grow = 1,
     .state = offsetof(iw3_edit_view_block, straighten_slider),
     .min = -449.0,
     .max = 449.0,
     .step = 1.0},
	{.kind = UI_EDIT,
     .id = ID_EDIT_STRAIGHTEN_EDIT,
     .text = DD_STR("Angle value"),
     .width = 52,
     .state = offsetof(iw3_edit_view_block, straighten_edit),
     .buffer = offsetof(iw3_edit_view_block, straighten_buf),
     .capacity = (uint32_t)sizeof(((iw3_edit_view_block*)0)->straighten_buf)},
	{.kind = UI_LABEL,
     .text = DD_STR("Horizontal perspective"),
     .state = (uint32_t)offsetof(iw3_edit_view_block, static_labels[2])},
	{.kind = UI_ROW, .children = 2, .gap = 6},
	{.kind = UI_SLIDER,
     .id = ID_EDIT_PERSP_H_SLIDER,
     .text = DD_STR("Horizontal perspective"),
     .grow = 1,
     .state = offsetof(iw3_edit_view_block, persp_h_slider),
     .min = -60.0,
     .max = 60.0,
     .step = 1.0},
	{.kind = UI_EDIT,
     .id = ID_EDIT_PERSP_H_EDIT,
     .text = DD_STR("Horizontal perspective value"),
     .width = 52,
     .state = offsetof(iw3_edit_view_block, persp_h_edit),
     .buffer = offsetof(iw3_edit_view_block, persp_h_buf),
     .capacity = (uint32_t)sizeof(((iw3_edit_view_block*)0)->persp_h_buf)},
	{.kind = UI_LABEL,
     .text = DD_STR("Vertical perspective"),
     .state = (uint32_t)offsetof(iw3_edit_view_block, static_labels[3])},
	{.kind = UI_ROW, .children = 2, .gap = 6},
	{.kind = UI_SLIDER,
     .id = ID_EDIT_PERSP_V_SLIDER,
     .text = DD_STR("Vertical perspective"),
     .grow = 1,
     .state = offsetof(iw3_edit_view_block, persp_v_slider),
     .min = -60.0,
     .max = 60.0,
     .step = 1.0},
	{.kind = UI_EDIT,
     .id = ID_EDIT_PERSP_V_EDIT,
     .text = DD_STR("Vertical perspective value"),
     .width = 52,
     .state = offsetof(iw3_edit_view_block, persp_v_edit),
     .buffer = offsetof(iw3_edit_view_block, persp_v_buf),
     .capacity = (uint32_t)sizeof(((iw3_edit_view_block*)0)->persp_v_buf)},
	{.kind = UI_ROW, .children = 8, .gap = 4},
	{.kind = UI_BUTTON,
     .id = ID_EDIT_ROTATE_LEFT,
     .state = offsetof(iw3_edit_view_block, rotate_left_btn),
     .text = DD_STR("Rotate left"),
     .icon = IW3_ICON_ROTATE_ANTICLOCKWISE,
     .style = UI_BUTTON_ICON},
	{.kind = UI_BUTTON,
     .id = ID_EDIT_ROTATE_RIGHT,
     .state = offsetof(iw3_edit_view_block, rotate_right_btn),
     .text = DD_STR("Rotate right"),
     .icon = IW3_ICON_ROTATE_CLOCKWISE,
     .style = UI_BUTTON_ICON},
	{.kind = UI_BUTTON,
     .id = ID_EDIT_AUTO_STRAIGHTEN,
     .state = offsetof(iw3_edit_view_block, auto_straighten_btn),
     .text = DD_STR("Auto straighten"),
     .icon = IW3_ICON_LIGHTBULB,
     .style = UI_BUTTON_ICON},
	{.kind = UI_BUTTON,
     .id = ID_EDIT_AUTO_DOCUMENT,
     .state = offsetof(iw3_edit_view_block, auto_document_btn),
     .text = DD_STR("Detect document"),
     .icon = IW3_ICON_SCAN_TEXT,
     .style = UI_BUTTON_ICON},
	{.kind = UI_BUTTON,
     .id = ID_EDIT_PERSPECTIVE_BTN,
     .state = offsetof(iw3_edit_view_block, perspective_btn),
     .icon = IW3_ICON_CORNERS,
     .style = UI_BUTTON_TOGGLE,
     .flags = UI_TOOLTIP | UI_BUTTON_ICON_ONLY},
	{.kind = UI_BUTTON,
     .id = ID_EDIT_CROP_BTN,
     .state = offsetof(iw3_edit_view_block, crop_btn),
     .icon = IW3_ICON_CROP,
     .style = UI_BUTTON_TOGGLE,
     .flags = UI_TOOLTIP | UI_BUTTON_ICON_ONLY},
	{.kind = UI_BUTTON,
     .id = ID_EDIT_RESET_CROP_BTN,
     .state = offsetof(iw3_edit_view_block, reset_crop_btn),
     .text = DD_STR("Reset crop"),
     .icon = IW3_ICON_RESET,
     .style = UI_BUTTON_ICON},
	{.kind = UI_BUTTON,
     .id = ID_EDIT_RESET_GEO_BTN,
     .state = offsetof(iw3_edit_view_block, reset_geo_btn),
     .text = DD_STR("Reset"),
     .icon = IW3_ICON_UNDO,
     .style = UI_BUTTON_ICON},

	/* Photo Colour */
	{.kind = UI_SEPARATOR, .id = ID_EDIT_COLOR_DIVIDER, .state = offsetof(iw3_edit_view_block, color_divider)},
	{.kind = UI_COLUMN,
     .id = ID_EDIT_COLOR_GROUP,
     .children = 12,
     .gap = IW3_GAP_COMPACT,
     .state = offsetof(iw3_edit_view_block, color_group)},
	{.kind = UI_LABEL,
     .text = DD_STR("Colour"),
     .icon = IW3_ICON_COLOR,
     .style = UI_TEXT_HEADING,
     .state = (uint32_t)offsetof(iw3_edit_view_block, static_labels[4])},
	{.kind = UI_CANVAS,
     .id = ID_EDIT_HISTOGRAM,
     .height = IW3_EDIT_HISTOGRAM_PAD + IW3_EDIT_HISTOGRAM_PLOT_H + IW3_EDIT_HISTOGRAM_TRACK_H,
     .state = offsetof(iw3_edit_view_block, histogram_canvas)},
	{.kind = UI_ROW, .children = 2, .gap = 6, .flags = UI_WRAP},
	{.kind = UI_LABEL,
     .width = 110,
     .text = DD_STR("Vibrance"),
     .state = (uint32_t)offsetof(iw3_edit_view_block, static_labels[5])},
	{.kind = UI_ROW, .children = 2, .gap = 6, .grow = 1},
	{.kind = UI_SLIDER,
     .id = ID_EDIT_VIBRANCE_SLIDER,
     .text = DD_STR("Vibrance"),
     .width = 48,
     .grow = 1,
     .state = offsetof(iw3_edit_view_block, vibrance_slider),
     .min = -100.0,
     .max = 100.0,
     .step = 1.0},
	{.kind = UI_EDIT,
     .id = ID_EDIT_VIBRANCE_EDIT,
     .text = DD_STR("Vibrance value"),
     .width = 52,
     .state = offsetof(iw3_edit_view_block, vibrance_edit),
     .buffer = offsetof(iw3_edit_view_block, vibrance_buf),
     .capacity = (uint32_t)sizeof(((iw3_edit_view_block*)0)->vibrance_buf)},
	{.kind = UI_ROW, .children = 2, .gap = 6, .flags = UI_WRAP},
	{.kind = UI_LABEL,
     .width = 110,
     .text = DD_STR("Darks"),
     .state = (uint32_t)offsetof(iw3_edit_view_block, static_labels[6])},
	{.kind = UI_ROW, .children = 2, .gap = 6, .grow = 1},
	{.kind = UI_SLIDER,
     .id = ID_EDIT_DARKS_SLIDER,
     .text = DD_STR("Darks"),
     .width = 48,
     .grow = 1,
     .state = offsetof(iw3_edit_view_block, darks_slider),
     .min = -100.0,
     .max = 100.0,
     .step = 1.0},
	{.kind = UI_EDIT,
     .id = ID_EDIT_DARKS_EDIT,
     .text = DD_STR("Darks value"),
     .width = 52,
     .state = offsetof(iw3_edit_view_block, darks_edit),
     .buffer = offsetof(iw3_edit_view_block, darks_buf),
     .capacity = (uint32_t)sizeof(((iw3_edit_view_block*)0)->darks_buf)},
	{.kind = UI_ROW, .children = 2, .gap = 6, .flags = UI_WRAP},
	{.kind = UI_LABEL,
     .width = 110,
     .text = DD_STR("Midtones"),
     .state = (uint32_t)offsetof(iw3_edit_view_block, static_labels[7])},
	{.kind = UI_ROW, .children = 2, .gap = 6, .grow = 1},
	{.kind = UI_SLIDER,
     .id = ID_EDIT_MIDTONES_SLIDER,
     .text = DD_STR("Midtones"),
     .width = 48,
     .grow = 1,
     .state = offsetof(iw3_edit_view_block, midtones_slider),
     .min = -100.0,
     .max = 100.0,
     .step = 1.0},
	{.kind = UI_EDIT,
     .id = ID_EDIT_MIDTONES_EDIT,
     .text = DD_STR("Midtones value"),
     .width = 52,
     .state = offsetof(iw3_edit_view_block, midtones_edit),
     .buffer = offsetof(iw3_edit_view_block, midtones_buf),
     .capacity = (uint32_t)sizeof(((iw3_edit_view_block*)0)->midtones_buf)},
	{.kind = UI_ROW, .children = 2, .gap = 6, .flags = UI_WRAP},
	{.kind = UI_LABEL,
     .width = 110,
     .text = DD_STR("Lights"),
     .state = (uint32_t)offsetof(iw3_edit_view_block, static_labels[8])},
	{.kind = UI_ROW, .children = 2, .gap = 6, .grow = 1},
	{.kind = UI_SLIDER,
     .id = ID_EDIT_LIGHTS_SLIDER,
     .text = DD_STR("Lights"),
     .width = 48,
     .grow = 1,
     .state = offsetof(iw3_edit_view_block, lights_slider),
     .min = -100.0,
     .max = 100.0,
     .step = 1.0},
	{.kind = UI_EDIT,
     .id = ID_EDIT_LIGHTS_EDIT,
     .text = DD_STR("Lights value"),
     .width = 52,
     .state = offsetof(iw3_edit_view_block, lights_edit),
     .buffer = offsetof(iw3_edit_view_block, lights_buf),
     .capacity = (uint32_t)sizeof(((iw3_edit_view_block*)0)->lights_buf)},
	{.kind = UI_ROW, .children = 2, .gap = 6, .flags = UI_WRAP},
	{.kind = UI_LABEL,
     .width = 110,
     .text = DD_STR("Contrast"),
     .state = (uint32_t)offsetof(iw3_edit_view_block, static_labels[9])},
	{.kind = UI_ROW, .children = 2, .gap = 6, .grow = 1},
	{.kind = UI_SLIDER,
     .id = ID_EDIT_CONTRAST_SLIDER,
     .text = DD_STR("Contrast"),
     .width = 48,
     .grow = 1,
     .state = offsetof(iw3_edit_view_block, contrast_slider),
     .min = -100.0,
     .max = 100.0,
     .step = 1.0},
	{.kind = UI_EDIT,
     .id = ID_EDIT_CONTRAST_EDIT,
     .text = DD_STR("Contrast value"),
     .width = 52,
     .state = offsetof(iw3_edit_view_block, contrast_edit),
     .buffer = offsetof(iw3_edit_view_block, contrast_buf),
     .capacity = (uint32_t)sizeof(((iw3_edit_view_block*)0)->contrast_buf)},
	{.kind = UI_ROW, .children = 2, .gap = 6, .flags = UI_WRAP},
	{.kind = UI_LABEL,
     .width = 110,
     .text = DD_STR("Brightness"),
     .state = (uint32_t)offsetof(iw3_edit_view_block, static_labels[10])},
	{.kind = UI_ROW, .children = 2, .gap = 6, .grow = 1},
	{.kind = UI_SLIDER,
     .id = ID_EDIT_BRIGHTNESS_SLIDER,
     .text = DD_STR("Brightness"),
     .width = 48,
     .grow = 1,
     .state = offsetof(iw3_edit_view_block, brightness_slider),
     .min = -100.0,
     .max = 100.0,
     .step = 1.0},
	{.kind = UI_EDIT,
     .id = ID_EDIT_BRIGHTNESS_EDIT,
     .text = DD_STR("Brightness value"),
     .width = 52,
     .state = offsetof(iw3_edit_view_block, brightness_edit),
     .buffer = offsetof(iw3_edit_view_block, brightness_buf),
     .capacity = (uint32_t)sizeof(((iw3_edit_view_block*)0)->brightness_buf)},
	{.kind = UI_ROW, .children = 2, .gap = 6, .flags = UI_WRAP},
	{.kind = UI_LABEL,
     .width = 110,
     .text = DD_STR("Saturation"),
     .state = (uint32_t)offsetof(iw3_edit_view_block, static_labels[11])},
	{.kind = UI_ROW, .children = 2, .gap = 6, .grow = 1},
	{.kind = UI_SLIDER,
     .id = ID_EDIT_SATURATION_SLIDER,
     .text = DD_STR("Saturation"),
     .width = 48,
     .grow = 1,
     .state = offsetof(iw3_edit_view_block, saturation_slider),
     .min = -100.0,
     .max = 100.0,
     .step = 1.0},
	{.kind = UI_EDIT,
     .id = ID_EDIT_SATURATION_EDIT,
     .text = DD_STR("Saturation value"),
     .width = 52,
     .state = offsetof(iw3_edit_view_block, saturation_edit),
     .buffer = offsetof(iw3_edit_view_block, saturation_buf),
     .capacity = (uint32_t)sizeof(((iw3_edit_view_block*)0)->saturation_buf)},
	{.kind = UI_ROW, .children = 2, .gap = 6, .flags = UI_WRAP},
	{.kind = UI_LABEL,
     .width = 110,
     .text = DD_STR("Temperature"),
     .state = (uint32_t)offsetof(iw3_edit_view_block, static_labels[12])},
	{.kind = UI_ROW, .children = 2, .gap = 6, .grow = 1},
	{.kind = UI_SLIDER,
     .id = ID_EDIT_TEMPERATURE_SLIDER,
     .text = DD_STR("Temperature"),
     .width = 48,
     .grow = 1,
     .state = offsetof(iw3_edit_view_block, temperature_slider),
     .min = -100.0,
     .max = 100.0,
     .step = 1.0},
	{.kind = UI_EDIT,
     .id = ID_EDIT_TEMPERATURE_EDIT,
     .text = DD_STR("Temperature value"),
     .width = 52,
     .state = offsetof(iw3_edit_view_block, temperature_edit),
     .buffer = offsetof(iw3_edit_view_block, temperature_buf),
     .capacity = (uint32_t)sizeof(((iw3_edit_view_block*)0)->temperature_buf)},
	{.kind = UI_ROW, .children = 2, .gap = 6, .flags = UI_WRAP},
	{.kind = UI_LABEL,
     .width = 110,
     .text = DD_STR("Tint"),
     .state = (uint32_t)offsetof(iw3_edit_view_block, static_labels[13])},
	{.kind = UI_ROW, .children = 2, .gap = 6, .grow = 1},
	{.kind = UI_SLIDER,
     .id = ID_EDIT_TINT_SLIDER,
     .text = DD_STR("Tint"),
     .width = 48,
     .grow = 1,
     .state = offsetof(iw3_edit_view_block, tint_slider),
     .min = -100.0,
     .max = 100.0,
     .step = 1.0},
	{.kind = UI_EDIT,
     .id = ID_EDIT_TINT_EDIT,
     .text = DD_STR("Tint value"),
     .width = 52,
     .state = offsetof(iw3_edit_view_block, tint_edit),
     .buffer = offsetof(iw3_edit_view_block, tint_buf),
     .capacity = (uint32_t)sizeof(((iw3_edit_view_block*)0)->tint_buf)},
	{.kind = UI_ROW, .children = 2, .gap = 4},
	{.kind = UI_BUTTON,
     .id = ID_EDIT_AUTO_COLOR,
     .state = offsetof(iw3_edit_view_block, auto_color_btn),
     .text = DD_STR("Auto colour"),
     .icon = IW3_ICON_LIGHTBULB,
     .style = UI_BUTTON_ICON},
	{.kind = UI_BUTTON,
     .id = ID_EDIT_RESET_COLOR,
     .state = offsetof(iw3_edit_view_block, reset_color_btn),
     .text = DD_STR("Reset colour"),
     .icon = IW3_ICON_UNDO,
     .style = UI_BUTTON_ICON},

	/* Media Trim */
	{.kind = UI_COLUMN,
     .id = ID_EDIT_MEDIA_TRIM_GROUP,
     .children = 3,
     .gap = IW3_GAP_COMPACT,
     .state = offsetof(iw3_edit_view_block, media_trim_group)},
	{.kind = UI_LABEL,
     .text = DD_STR("Trim"),
     .icon = IW3_ICON_CUT,
     .style = UI_TEXT_HEADING,
     .state = (uint32_t)offsetof(iw3_edit_view_block, static_labels[14])},
	{.kind = UI_LABEL,
     .id = ID_EDIT_MEDIA_NOTE,
     .state = offsetof(iw3_edit_view_block, media_note_label),
     .buffer = offsetof(iw3_edit_view_block, media_note_buf),
     .capacity = (uint32_t)sizeof(((iw3_edit_view_block*)0)->media_note_buf),
     .flags = UI_WRAP},
	{.kind = UI_ROW, .children = 3, .gap = 4},
	{.kind = UI_BUTTON,
     .id = ID_EDIT_TRIM_START,
     .state = offsetof(iw3_edit_view_block, trim_start_btn),
     .text = DD_STR("Start here (I)")},
	{.kind = UI_BUTTON,
     .id = ID_EDIT_TRIM_END,
     .state = offsetof(iw3_edit_view_block, trim_end_btn),
     .text = DD_STR("End here (O)")},
	{.kind = UI_BUTTON,
     .id = ID_EDIT_TRIM_RESET,
     .state = offsetof(iw3_edit_view_block, trim_reset_btn),
     .text = DD_STR("Keep all"),
     .icon = IW3_ICON_UNDO},

	/* Media Play */
	{.kind = UI_COLUMN,
     .id = ID_EDIT_MEDIA_PLAY_GROUP,
     .children = 4,
     .gap = IW3_GAP_COMPACT,
     .state = offsetof(iw3_edit_view_block, media_play_group)},
	{.kind = UI_ROW, .children = 3, .gap = 4},
	{.kind = UI_BUTTON,
     .id = ID_EDIT_MEDIA_PLAY_BTN,
     .state = offsetof(iw3_edit_view_block, media_play_btn),
     .text = DD_STR("Play"),
     .icon = IW3_ICON_PLAY},
	{.kind = UI_BUTTON,
     .id = ID_EDIT_MEDIA_PAUSE_BTN,
     .state = offsetof(iw3_edit_view_block, media_pause_btn),
     .text = DD_STR("Pause"),
     .icon = IW3_ICON_PAUSE},
	{.kind = UI_BUTTON,
     .id = ID_EDIT_MEDIA_STOP_BTN,
     .state = offsetof(iw3_edit_view_block, media_stop_btn),
     .text = DD_STR("Stop"),
     .icon = IW3_ICON_STOP},
	{.kind = UI_LABEL,
     .id = ID_EDIT_MEDIA_SEEK_LABEL,
     .state = offsetof(iw3_edit_view_block, media_seek_label),
     .buffer = offsetof(iw3_edit_view_block, media_seek_buf),
     .capacity = (uint32_t)sizeof(((iw3_edit_view_block*)0)->media_seek_buf)},
	{.kind = UI_SLIDER,
     .id = ID_EDIT_MEDIA_SEEK_SLIDER,
     .text = DD_STR("Seek"),
     .state = offsetof(iw3_edit_view_block, media_seek_slider),
     .min = 0.0,
     .max = 1000.0,
     .step = 1.0},
	{.kind = UI_LABEL,
     .id = ID_EDIT_MEDIA_METADATA,
     .state = offsetof(iw3_edit_view_block, media_metadata_label),
     .buffer = offsetof(iw3_edit_view_block, media_metadata_buf),
     .capacity = (uint32_t)sizeof(((iw3_edit_view_block*)0)->media_metadata_buf),
     .flags = UI_WRAP},

	/* Media Volume & Sound */
	{.kind = UI_SLIDER,
     .id = ID_EDIT_MEDIA_VOLUME_SLIDER,
     .text = DD_STR("Volume"),
     .state = offsetof(iw3_edit_view_block, media_volume_slider),
     .min = 0.0,
     .max = 100.0,
     .step = 1.0},
	{.kind = UI_CHECK,
     .id = ID_EDIT_REMOVE_SOUND,
     .state = offsetof(iw3_edit_view_block, remove_sound_check),
     .text = DD_STR("Remove the sound")},

	/* Media Rotate */
	{.kind = UI_COLUMN,
     .id = ID_EDIT_TURN_GROUP,
     .children = 2,
     .gap = IW3_GAP_COMPACT,
     .state = offsetof(iw3_edit_view_block, turn_group)},
	{.kind = UI_LABEL,
     .text = DD_STR("Rotate"),
     .icon = IW3_ICON_ROTATE_CLOCKWISE,
     .style = UI_TEXT_HEADING,
     .state = (uint32_t)offsetof(iw3_edit_view_block, static_labels[15])},
	{.kind = UI_ROW, .children = 3, .gap = 4},
	{.kind = UI_BUTTON,
     .id = ID_EDIT_TURN_LEFT,
     .state = offsetof(iw3_edit_view_block, turn_left_btn),
     .text = DD_STR("Left"),
     .icon = IW3_ICON_ROTATE_ANTICLOCKWISE},
	{.kind = UI_BUTTON,
     .id = ID_EDIT_TURN_RIGHT,
     .state = offsetof(iw3_edit_view_block, turn_right_btn),
     .text = DD_STR("Right"),
     .icon = IW3_ICON_ROTATE_CLOCKWISE},
	{.kind = UI_BUTTON,
     .id = ID_EDIT_TURN_RESET,
     .state = offsetof(iw3_edit_view_block, turn_reset_btn),
     .text = DD_STR("Reset"),
     .icon = IW3_ICON_UNDO},

	/* Save options */
	{.kind = UI_SEPARATOR, .id = ID_EDIT_SAVE_DIVIDER, .state = offsetof(iw3_edit_view_block, save_divider)},
	{.kind = UI_COLUMN,
     .id = ID_EDIT_SAVE_GROUP,
     .children = 6,
     .gap = IW3_GAP_COMPACT,
     .state = offsetof(iw3_edit_view_block, save_group)},
	{.kind = UI_LABEL,
     .text = DD_STR("Save options"),
     .icon = IW3_ICON_SAVE,
     .style = UI_TEXT_HEADING,
     .state = (uint32_t)offsetof(iw3_edit_view_block, static_labels[16])},
	{.kind = UI_LABEL,
     .id = ID_EDIT_HDR_NOTICE,
     .state = offsetof(iw3_edit_view_block, hdr_notice_label),
     .buffer = offsetof(iw3_edit_view_block, hdr_notice_buf),
     .capacity = (uint32_t)sizeof(((iw3_edit_view_block*)0)->hdr_notice_buf),
     .flags = UI_WRAP | UI_HIDDEN},
	{.kind = UI_LABEL,
     .id = ID_EDIT_BACKUP_NOTE,
     .state = offsetof(iw3_edit_view_block, backup_note_label),
     .buffer = offsetof(iw3_edit_view_block, backup_note_buf),
     .capacity = (uint32_t)sizeof(((iw3_edit_view_block*)0)->backup_note_buf),
     .flags = UI_WRAP},
	{.kind = UI_CHECK,
     .id = ID_EDIT_INDEX_FIRST_CHECK,
     .state = offsetof(iw3_edit_view_block, index_first_check),
     .text = DD_STR("Write MP4s with their index at the front")},
	{.kind = UI_CHECK,
     .id = ID_EDIT_REPAIR_CHECK,
     .state = offsetof(iw3_edit_view_block, repair_check),
     .text = DD_STR("Attempt to fix damaged files (don't fail on file errors)")},
	{.kind = UI_COLUMN,
     .id = ID_EDIT_QUALITY_GROUP,
     .children = 7,
     .gap = IW3_GAP_COMPACT,
     .state = offsetof(iw3_edit_view_block, quality_group)},
	{.kind = UI_ROW, .children = 2, .gap = 6, .flags = UI_WRAP},
	{.kind = UI_LABEL,
     .width = 128,
     .flags = UI_WRAP,
     .text = DD_STR("JPEG save quality"),
     .state = (uint32_t)offsetof(iw3_edit_view_block, static_labels[17])},
	{.kind = UI_ROW, .children = 2, .gap = 6, .grow = 1},
	{.kind = UI_SLIDER,
     .id = ID_EDIT_JPEG_QUALITY,
     .text = DD_STR("JPEG save quality"),
     .width = 48,
     .grow = 1,
     .state = offsetof(iw3_edit_view_block, jpeg_quality_slider),
     .min = 1.0,
     .max = 100.0,
     .step = 1.0},
	{.kind = UI_NUMBER,
     .id = ID_EDIT_JPEG_QUALITY_NUMBER,
     .text = DD_STR("JPEG save quality"),
     .width = 56,
     .style = UI_NUMBER_PLAIN,
     .state = offsetof(iw3_edit_view_block, jpeg_quality_number),
     .min = 1.0,
     .max = 100.0,
     .step = 1.0},
	{.kind = UI_ROW, .children = 2, .gap = 6, .flags = UI_WRAP},
	{.kind = UI_LABEL,
     .width = 128,
     .flags = UI_WRAP,
     .text = DD_STR("WebP save quality"),
     .state = (uint32_t)offsetof(iw3_edit_view_block, static_labels[18])},
	{.kind = UI_ROW, .children = 2, .gap = 6, .grow = 1},
	{.kind = UI_SLIDER,
     .id = ID_EDIT_WEBP_QUALITY,
     .text = DD_STR("WebP save quality"),
     .width = 48,
     .grow = 1,
     .state = offsetof(iw3_edit_view_block, webp_quality_slider),
     .min = 1.0,
     .max = 100.0,
     .step = 1.0},
	{.kind = UI_NUMBER,
     .id = ID_EDIT_WEBP_QUALITY_NUMBER,
     .text = DD_STR("WebP save quality"),
     .width = 56,
     .style = UI_NUMBER_PLAIN,
     .state = offsetof(iw3_edit_view_block, webp_quality_number),
     .min = 1.0,
     .max = 100.0,
     .step = 1.0},
	{.kind = UI_CHECK,
     .id = ID_EDIT_WEBP_LOSSLESS,
     .state = offsetof(iw3_edit_view_block, webp_lossless_check),
     .text = DD_STR("WebP lossless compression")},
	{.kind = UI_ROW, .children = 2, .gap = 6, .flags = UI_WRAP},
	{.kind = UI_LABEL,
     .width = 128,
     .flags = UI_WRAP,
     .text = DD_STR("JPEG XL save quality"),
     .state = (uint32_t)offsetof(iw3_edit_view_block, static_labels[19])},
	{.kind = UI_ROW, .children = 2, .gap = 6, .grow = 1},
	{.kind = UI_SLIDER,
     .id = ID_EDIT_JXL_QUALITY,
     .text = DD_STR("JPEG XL save quality"),
     .width = 48,
     .grow = 1,
     .state = offsetof(iw3_edit_view_block, jxl_quality_slider),
     .min = 1.0,
     .max = 100.0,
     .step = 1.0},
	{.kind = UI_NUMBER,
     .id = ID_EDIT_JXL_QUALITY_NUMBER,
     .text = DD_STR("JPEG XL save quality"),
     .width = 56,
     .style = UI_NUMBER_PLAIN,
     .state = offsetof(iw3_edit_view_block, jxl_quality_number),
     .min = 1.0,
     .max = 100.0,
     .step = 1.0},
	{.kind = UI_CHECK,
     .id = ID_EDIT_JXL_LOSSLESS,
     .state = offsetof(iw3_edit_view_block, jxl_lossless_check),
     .text = DD_STR("JPEG XL lossless compression")},
	{.kind = UI_ROW, .children = 2, .gap = 6, .flags = UI_WRAP},
	{.kind = UI_LABEL,
     .width = 128,
     .flags = UI_WRAP,
     .text = DD_STR("AVIF save quality"),
     .state = (uint32_t)offsetof(iw3_edit_view_block, static_labels[20])},
	{.kind = UI_ROW, .children = 2, .gap = 6, .grow = 1},
	{.kind = UI_SLIDER,
     .id = ID_EDIT_AVIF_QUALITY,
     .text = DD_STR("AVIF save quality"),
     .width = 48,
     .grow = 1,
     .state = offsetof(iw3_edit_view_block, avif_quality_slider),
     .min = 1.0,
     .max = 100.0,
     .step = 1.0},
	{.kind = UI_NUMBER,
     .id = ID_EDIT_AVIF_QUALITY_NUMBER,
     .text = DD_STR("AVIF save quality"),
     .width = 56,
     .style = UI_NUMBER_PLAIN,
     .state = offsetof(iw3_edit_view_block, avif_quality_number),
     .min = 1.0,
     .max = 100.0,
     .step = 1.0},
	{.kind = UI_CHECK,
     .id = ID_EDIT_AVIF_LOSSLESS,
     .state = offsetof(iw3_edit_view_block, avif_lossless_check),
     .text = DD_STR("AVIF lossless compression")},
};

/* The view's rows are its own from the start: its controls take updates before any window shows it. */
static iw3_edit_view_module g_edit = {
	.block = {.view = {.def = edit_view_def,
                       .count = (uint32_t)(sizeof edit_view_def / sizeof edit_view_def[0]),
                       .size = (uint32_t)sizeof(iw3_edit_view_block),
                       .name = DD_STR("edit")},
              .canvas = {.wants = UI_CANVAS_POINTER | UI_CANVAS_HOVER | UI_CANVAS_WHEEL | UI_CANVAS_KEYS |
                                  UI_CANVAS_SNAPSHOT},
              .histogram_canvas = {.wants = UI_CANVAS_POINTER | UI_CANVAS_HOVER | UI_CANVAS_SNAPSHOT},
              .scrubber_canvas = {.wants = UI_CANVAS_POINTER | UI_CANVAS_HOVER | UI_CANVAS_SNAPSHOT},
              .media_canvas = {.wants = UI_CANVAS_POINTER | UI_CANVAS_HOVER | UI_CANVAS_SNAPSHOT},
              .media_volume_slider = {.value = 100.0}},
	.corner_drag = -1,
	.tone_handle = -1,
};

static ui_view* edit_view_get(void)
{
	edit_ensure_init();
	return &g_edit.block.view;
}

const iw3_view_ops iw3_view_edit_ops = {
	.type = IW3_VIEW_TYPE_EDIT,
	.view = edit_view_get,
	.fn = edit_view_fn,
	.activate = edit_activate,
	.deactivate = edit_deactivate,
	.refresh = edit_refresh,
	.can_exit = edit_can_exit,
	.escape = edit_escape,
	.exit = edit_exit,
	.title = edit_title,
	.status = edit_status,
	.bars = edit_bars,
	.key_down = edit_key_down,
};
