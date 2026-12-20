// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: The application's Linux/macOS glue: no hardware video decode for FFmpeg to use - the counterpart
// of platform_win_av.c.

#include "av_format.h"

/* ---- Media --------------------------------------------------------------------------------------------------- */

iw3_av_hw_decode_target iw3_av_platform_hw_decode_target(void)
{
	iw3_av_hw_decode_target target;
	target.device_type = 0;
	target.pix_fmt = AV_PIX_FMT_NONE;
	return target;
}

bool iw3_av_platform_hw_decode_supported(struct AVBufferRef* device, enum AVCodecID codec, int32_t bit_depth,
                                         int32_t width, int32_t height)
{
	(void)device;
	(void)codec;
	(void)bit_depth;
	(void)width;
	(void)height;
	return false;
}

bool iw3_av_platform_hw_device_usable(struct AVBufferRef* device)
{
	(void)device;
	return false;
}

struct AVBufferRef* iw3_av_platform_create_hw_device(int32_t device_type)
{
	(void)device_type;
	return NULL;
}

void iw3_av_platform_decode_lock(const struct AVHWFramesContext* frames, iw3_av_video_picture* picture)
{
	(void)frames;
	(void)picture;
}
