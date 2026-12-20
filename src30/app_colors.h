// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: The app's own colours beside the UI's palette: highlights and BGRA pixel blending helpers.

#ifndef IW3_APP_COLORS_H
#define IW3_APP_COLORS_H

#include "libdesktop/draw/color.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* Packed 0xAABBGGRR colours (blue-green-red in the low 24 bits, opaque alpha 0xFF). */
static const uint32_t IW3_COLOR_RANK_BACKGROUND = UINT32_C(0xFF997711);
static const uint32_t IW3_COLOR_SIDECAR_BACKGROUND = UINT32_C(0xFF6677CC);

static inline draw_color iw3_color_rank_background(void)
{
	return draw_color_from_color32(IW3_COLOR_RANK_BACKGROUND);
}

static inline draw_color iw3_color_sidecar_background(void)
{
	return draw_color_from_color32(IW3_COLOR_SIDECAR_BACKGROUND);
}

/* Packs 8-bit R, G, B, A into BGRA8 (B in byte 0, G in byte 1, R in byte 2, A in byte 3). */
static inline uint32_t iw3_pack_bgra(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
	return (uint32_t)b | ((uint32_t)g << 8) | ((uint32_t)r << 16) | ((uint32_t)a << 24);
}

/* Blends foreground BGRA onto background BGRA using alpha 0..255. */
static inline uint32_t iw3_blend_constant_bgra(uint32_t bg, uint32_t fg, uint32_t alpha)
{
	const uint32_t inv = 255u - alpha;
	const uint32_t b = ((bg & 0xFFu) * inv + (fg & 0xFFu) * alpha + 127u) / 255u;
	const uint32_t g = (((bg >> 8) & 0xFFu) * inv + ((fg >> 8) & 0xFFu) * alpha + 127u) / 255u;
	const uint32_t r = (((bg >> 16) & 0xFFu) * inv + ((fg >> 16) & 0xFFu) * alpha + 127u) / 255u;
	const uint32_t a = (((bg >> 24) & 0xFFu) * inv + ((fg >> 24) & 0xFFu) * alpha + 127u) / 255u;
	return (b & 0xFFu) | ((g & 0xFFu) << 8) | ((r & 0xFFu) << 16) | ((a & 0xFFu) << 24);
}

#ifdef __cplusplus
}
#endif

#endif
