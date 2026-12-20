#ifndef IW10_DIB_SCALE_H
#define IW10_DIB_SCALE_H

#include "iw_base.h"

typedef struct iw_dib_sample
{
	uint32_t first;
	uint32_t second;
	uint32_t weight;
} iw_dib_sample;

typedef struct iw_dib_samples
{
	const iw_dib_sample* p;
	size_t len;
} iw_dib_samples;

/* Blends four straight-alpha BGRA samples, with x and y weights in 0..256. */
uint32_t iw_dib_interpolate(const uint32_t colours[4], uint32_t x, uint32_t y);

/* Each sample's indices are in both source rows, and dst holds four bytes per sample without overlapping them. */
typedef void (*iw_dib_bilinear_row)(dd_view_u32 top, dd_view_u32 bottom, iw_dib_samples columns, uint32_t y,
                                    dd_slice_u8 dst);

/* Null when the CPU or OS does not support SSE2. */
iw_dib_bilinear_row iw_dib_bilinear_sse2(void);

#endif
