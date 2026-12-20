// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Non-Windows platforms (Linux and macOS) play media through the bundled FFmpeg decoders directly,
// so the optional platform system-codec fallback stays a no-op here (MediaLinux.cpp).

#include "av_format.h"
#include "av_host.h"

void iw3_media_system_probe(dd_string path, const iw3_cancel* cancel, uint32_t gen, iw3_media_info* out)
{
	(void)path;
	(void)cancel;
	(void)gen;
	iw3_media_info_init(out);
}

iw3_image* iw3_media_system_poster(dd_string path, int32_t max_width, int32_t max_height, const iw3_cancel* cancel,
                                   uint32_t gen)
{
	(void)path;
	(void)max_width;
	(void)max_height;
	(void)cancel;
	(void)gen;
	return NULL;
}

iw3_media_system_decoder* iw3_media_system_open(dd_string path, bool video)
{
	(void)path;
	(void)video;
	return NULL;
}

void iw3_media_system_decoder_destroy(iw3_media_system_decoder* self)
{
	(void)self;
}

dd_string iw3_media_system_decoder_error(const iw3_media_system_decoder* self)
{
	(void)self;
	return iw3_string_empty();
}

bool iw3_media_system_decoder_has_video(const iw3_media_system_decoder* self)
{
	(void)self;
	return false;
}

bool iw3_media_system_decoder_has_audio(const iw3_media_system_decoder* self)
{
	(void)self;
	return false;
}

bool iw3_media_system_decoder_can_seek(const iw3_media_system_decoder* self)
{
	(void)self;
	return false;
}

bool iw3_media_system_decoder_duration(const iw3_media_system_decoder* self, int64_t* out_duration)
{
	(void)self;
	(void)out_duration;
	return false;
}

bool iw3_media_system_decoder_decode_audio(iw3_media_system_decoder* self, const iw3_media_audio_format* format)
{
	(void)self;
	(void)format;
	return false;
}

iw3_media_read_result iw3_media_system_decoder_read_video(iw3_media_system_decoder* self, iw3_media_video_frame* frame)
{
	(void)self;
	(void)frame;
	return IW3_MEDIA_READ_FAILED;
}

iw3_media_read_result iw3_media_system_decoder_read_audio(iw3_media_system_decoder* self, iw3_media_audio_block* block)
{
	(void)self;
	(void)block;
	return IW3_MEDIA_READ_FAILED;
}

bool iw3_media_system_decoder_seek(iw3_media_system_decoder* self, int64_t time)
{
	(void)self;
	(void)time;
	return false;
}

bool iw3_media_native_scoped_unavailable_begin(void)
{
	return false;
}

void iw3_media_native_scoped_unavailable_end(bool previous)
{
	(void)previous;
}

void iw3_av_host_set_unavailable(bool unavailable)
{
	(void)unavailable;
}

bool iw3_av_host_available(void)
{
	return false;
}
