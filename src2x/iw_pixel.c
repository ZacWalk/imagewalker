/* ImageWalker 2.0, 2.2 and 2.3 in C: pixel rows (WP4).

   These are the legacy's PixelTraits and SurfaceLock, format by format: GetLine, SetLine and RenderLine of ImagingLock.h,
   with the conversions of Legacy.h (Convert1to32 ... Convert24to32, IndexesToRGBA). Each format's arithmetic is written
   out as the legacy has it, so the bytes it reads and writes are the legacy's. */

#include "iw_image.h"

/* The 16-bit words of a row, which the legacy reads as shorts in memory order. */
static uint32_t iw_row_u16(const uint8_t* row, int32_t x)
{
	return (uint32_t)row[2 * (size_t)x] | ((uint32_t)row[2 * (size_t)x + 1] << 8);
}

static uint32_t iw_row_u24(const uint8_t* row, int32_t x)
{
	const uint8_t* p = row + 3 * (size_t)x;
	return iw_word(p[0], p[1], p[2], 0xFF);
}

static uint32_t iw_row_u32(const uint8_t* row, int32_t x)
{
	const uint8_t* p = row + 4 * (size_t)x;
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* The index of pixel x in a packed row: PF1 has the first pixel in the high bit of its byte, and so on. */
static uint32_t iw_row_index(const uint8_t* row, int32_t x, iw_pixel_format format)
{
	switch (format)
	{
	case IW_PF_PALETTE1: return (row[x >> 3] >> (7 - (x & 7))) & 0x1u;
	case IW_PF_PALETTE2: return (row[x >> 2] >> (6 - 2 * (x & 3))) & 0x3u;
	default: return (x & 1) ? (row[x >> 1] & 0x0Fu) : (row[x >> 1] >> 4);
	}
}

void iw_page_get_line(const iw_page* page, int32_t y, int32_t x, int32_t count, uint32_t* out)
{
	const uint8_t* row = iw_page_row(page, y);
	int32_t i;

	IW_CHECK(x >= 0 && count >= 0 && x <= page->width - count);
	switch (page->format)
	{
	case IW_PF_PALETTE1:
	case IW_PF_PALETTE2:
	case IW_PF_PALETTE4:
		for (i = 0; i < count; ++i) out[i] = iw_row_index(row, x + i, page->format);
		break;
	case IW_PF_PALETTE8:
	case IW_PF_PALETTE8_ALPHA:
		for (i = 0; i < count; ++i) out[i] = row[x + i];
		break;
	case IW_PF_GRAY8:
		for (i = 0; i < count; ++i)
		{
			const uint32_t c = row[x + i];
			out[i] = iw_word(c, c, c, 0xFF);
		}
		break;
	case IW_PF_555:
		for (i = 0; i < count; ++i) out[i] = iw_word_from_555(iw_row_u16(row, x + i));
		break;
	case IW_PF_565:
		for (i = 0; i < count; ++i) out[i] = iw_word_from_565(iw_row_u16(row, x + i));
		break;
	case IW_PF_24:
		for (i = 0; i < count; ++i) out[i] = iw_row_u24(row, x + i);
		break;
	case IW_PF_32:
		/* The fourth byte of an opaque 32-bit pixel is not alpha, so it is replaced rather than copied. */
		for (i = 0; i < count; ++i)
		{
			const uint32_t c = iw_row_u32(row, x + i);
			out[i] = iw_word(c & 0xFFu, (c >> 8) & 0xFFu, (c >> 16) & 0xFFu, 0xFF);
		}
		break;
	case IW_PF_32_ALPHA:
		for (i = 0; i < count; ++i) out[i] = iw_row_u32(row, x + i);
		break;
	default: IW_CHECK(0);
	}
}

void iw_page_set_line(iw_page* page, int32_t y, int32_t x, int32_t count, const uint32_t* in)
{
	uint8_t* row = iw_page_row(page, y);
	int32_t i;

	IW_CHECK(x >= 0 && count >= 0 && x <= page->width - count);
	switch (page->format)
	{
	case IW_PF_PALETTE1:
		for (i = 0; i < count; ++i)
		{
			const int32_t xx = x + i;
			const uint8_t mask = (uint8_t)(0x80u >> (xx & 7));
			if (in[i] != 0) row[xx >> 3] |= mask;
			else row[xx >> 3] &= (uint8_t)~mask;
		}
		break;
	case IW_PF_PALETTE2:
		for (i = 0; i < count; ++i)
		{
			const int32_t xx = x + i;
			const uint8_t shift = (uint8_t)(6 - 2 * (xx & 3));
			const uint8_t mask = (uint8_t)(0x3u << shift);
			row[xx >> 2] = (uint8_t)((row[xx >> 2] & ~mask) | ((in[i] & 0x3u) << shift));
		}
		break;
	case IW_PF_PALETTE4:
		for (i = 0; i < count; ++i)
		{
			const int32_t xx = x + i;
			const uint8_t c = (uint8_t)(in[i] & 0x0Fu);
			uint8_t* p = row + (xx >> 1);
			if (xx & 1) *p = (uint8_t)((*p & 0xF0u) | c);
			else *p = (uint8_t)((*p & 0x0Fu) | (c << 4));
		}
		break;
	case IW_PF_PALETTE8:
	case IW_PF_PALETTE8_ALPHA:
	case IW_PF_GRAY8:
		for (i = 0; i < count; ++i) row[x + i] = (uint8_t)in[i];
		break;
	case IW_PF_555:
		for (i = 0; i < count; ++i)
		{
			const uint16_t v = iw_555_from_word(in[i]);
			row[2 * (size_t)(x + i)] = (uint8_t)v;
			row[2 * (size_t)(x + i) + 1] = (uint8_t)(v >> 8);
		}
		break;
	case IW_PF_565:
		for (i = 0; i < count; ++i)
		{
			const uint16_t v = iw_565_from_word(in[i]);
			row[2 * (size_t)(x + i)] = (uint8_t)v;
			row[2 * (size_t)(x + i) + 1] = (uint8_t)(v >> 8);
		}
		break;
	case IW_PF_24:
		for (i = 0; i < count; ++i)
		{
			uint8_t* p = row + 3 * (size_t)(x + i);
			p[0] = iw_b0(in[i]);
			p[1] = iw_b1(in[i]);
			p[2] = iw_b2(in[i]);
		}
		break;
	case IW_PF_32:
	case IW_PF_32_ALPHA:
		for (i = 0; i < count; ++i)
		{
			uint8_t* p = row + 4 * (size_t)(x + i);
			p[0] = iw_b0(in[i]);
			p[1] = iw_b1(in[i]);
			p[2] = iw_b2(in[i]);
			p[3] = iw_b3(in[i]);
		}
		break;
	default: IW_CHECK(0);
	}
}

/* The page's background as the legacy's composite uses it: SwapRB of its COLORREF, so byte 0 is the blue the pixels hold. */
static uint32_t iw_page_background_word(const iw_page* page)
{
	const uint32_t bg = page->background;
	return iw_word(iw_b2(bg), iw_b1(bg), iw_b0(bg), iw_b3(bg));
}

/* round(v / 255) for any v a 255 by 255 blend can reach (the legacy's Div255 inside RenderLine). */
static uint32_t iw_div255(uint32_t v)
{
	const uint32_t t = v + 128;
	return (t + (t >> 8)) >> 8;
}

void iw_page_render_line(const iw_page* page, int32_t y, int32_t x, int32_t count, uint32_t* out)
{
	const uint32_t entries = iw_palette_entries(page->format);
	const bool alpha = iw_format_has_alpha(page->format);
	int32_t i;

	iw_page_get_line(page, y, x, count, out);
	if (entries != 0)
	{
		for (i = 0; i < count; ++i) out[i] = page->palette[out[i]];
	}
	if (alpha)
	{
		const uint32_t bg = iw_page_background_word(page);
		const uint32_t rr = iw_b0(bg);
		const uint32_t gg = iw_b1(bg);
		const uint32_t bb = iw_b2(bg);
		for (i = 0; i < count; ++i)
		{
			const uint32_t c = out[i];
			const uint32_t aa = iw_b3(c);
			const uint32_t aaNeg = 255 - aa;
			out[i] = iw_div255(rr * aaNeg + iw_b0(c) * aa) | (iw_div255(gg * aaNeg + iw_b1(c) * aa) << 8) |
			         (iw_div255(bb * aaNeg + iw_b2(c) * aa) << 16) | 0xFF000000u;
		}
	}
	else
	{
		for (i = 0; i < count; ++i) out[i] |= 0xFF000000u;
	}
}

void iw_page_read_straight_line(const iw_page* page, int32_t y, int32_t x, int32_t count, uint32_t* out)
{
	const bool palette = iw_palette_entries(page->format) != 0;
	const bool transparent = (page->flags & IW_PAGE_HAS_TRANSPARENT) != 0;
	int32_t i;

	iw_page_get_line(page, y, x, count, out);
	if (!palette) return;
	for (i = 0; i < count; ++i)
	{
		const uint32_t index = out[i] & 0xFFu;
		uint32_t pixel = page->palette[index];
		if (!iw_format_has_alpha(page->format)) pixel |= 0xFF000000u;
		if (transparent && index == page->transparent) pixel &= 0x00FFFFFFu;
		out[i] = pixel;
	}
}

bool iw_page_has_source_alpha(const iw_page* page)
{
	return iw_format_has_alpha(page->format) ||
	       (iw_palette_entries(page->format) != 0 && (page->flags & IW_PAGE_HAS_TRANSPARENT) != 0);
}

uint32_t iw_premultiply(uint32_t w)
{
	const uint32_t a = iw_b3(w);
	if (a == 255) return w;
	return iw_word((iw_b0(w) * a + 127) / 255, (iw_b1(w) * a + 127) / 255, (iw_b2(w) * a + 127) / 255, a);
}

uint32_t iw_unpremultiply_straight(uint32_t w)
{
	const uint32_t a = iw_b3(w);
	uint32_t r;
	uint32_t g;
	uint32_t b;

	if (a == 0) return 0;
	if (a == 255) return w;
	r = (iw_b0(w) * 255 + a / 2) / a;
	g = (iw_b1(w) * 255 + a / 2) / a;
	b = (iw_b2(w) * 255 + a / 2) / a;
	return iw_word(r < 255 ? r : 255, g < 255 ? g : 255, b < 255 ? b : 255, a);
}

uint32_t iw_unpremultiply_fixed(uint32_t w)
{
	const uint32_t a = iw_b3(w);
	uint32_t k;
	uint32_t r;
	uint32_t g;
	uint32_t b;

	if (a == 0) return 0;
	if (a == 255) return w;
	/* 255 / a in 16.16. A premultiplied channel never exceeds its own alpha. */
	k = (255u << 16) / a;
	r = ((uint32_t)iw_b0(w) * k + 0x8000u) >> 16;
	g = ((uint32_t)iw_b1(w) * k + 0x8000u) >> 16;
	b = ((uint32_t)iw_b2(w) * k + 0x8000u) >> 16;
	return iw_word(r < 255 ? r : 255, g < 255 ? g : 255, b < 255 ? b : 255, a);
}
