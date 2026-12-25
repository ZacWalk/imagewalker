/* ImageWalker 2.0, 2.2 and 2.3 in C: the image model and the imaging engine.

   The model is the legacy's, with its pixel formats, row order and rounding, because the pixels the user sees depend on
   them. A page is a bitmap whose rows are stored bottom-up, as a DIB stores them, with its palette and flags. A pixel word
   is the little-endian DWORD of four bytes: byte 0 is the lowest and comes first in memory. The legacy calls byte 0 R,
   but for a DIB pixel it is blue; iw_b0 names it by position, so nothing here depends on the name. Every rounding, shift
   and clamp is the legacy's, and each function says where its formula comes from.

   Scalar code defines every result. A SIMD path, if one is ever added, lives in a fenced file and is tested against it.
   Nothing here allocates except into an arena the caller gives, and nothing calls the Windows SDK except the drawing
   functions, which take the device context they draw into.

   Thumbnails: a folder keeps them in two slot pools (iw_folder.h). iw_thumb_plan says which pool and format a picture's
   thumbnail takes, and iw_thumb_render draws it into a slot of that pool. */

#ifndef IW_IMAGE_H
#define IW_IMAGE_H

#include "iw_base.h"
#include "iw_sys.h"
#include "iw_work.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- Pixel words and formats -------------------------------------------------------------------------------------- */

/* The stored formats, numbered as the legacy's PixelFormat (the golden files use these numbers). */
typedef enum iw_pixel_format
{
	IW_PF_PALETTE1,       /* 1-bit indices into a palette of 2 */
	IW_PF_PALETTE2,       /* 2-bit indices into 4 */
	IW_PF_PALETTE4,       /* 4-bit indices into 16 */
	IW_PF_PALETTE8,       /* 8-bit indices into 256 */
	IW_PF_PALETTE8_ALPHA, /* 8-bit indices into 256 entries that carry alpha */
	IW_PF_GRAY8,          /* one byte of grey */
	IW_PF_555,            /* 16 bits: 5 bits of blue, green and red, as the DIB 16-bit BI_RGB layout */
	IW_PF_565,            /* 16 bits: 5 blue, 6 green, 5 red */
	IW_PF_24,             /* three bytes */
	IW_PF_32,             /* four bytes; the fourth is not alpha and reads as 0xFF */
	IW_PF_32_ALPHA,       /* four bytes with straight alpha in the fourth */
	IW_PF_COUNT
} iw_pixel_format;

/* Page flags, as the legacy's PageFlags. The disposal method is in bits 8 to 10 (1: background, 2: previous). */
enum
{
	IW_PAGE_HAS_BACKGROUND = 0x02,
	IW_PAGE_HAS_TRANSPARENT = 0x04,
	IW_PAGE_HAS_TIME_DELAY = 0x08,
	IW_PAGE_DISPOSE_BACKGROUND = 0x100,
	IW_PAGE_DISPOSE_PREVIOUS = 0x200,
	IW_PAGE_DISPOSAL_MASK = 0x700
};

/* Image flags, as the legacy's ImageFlags. */
enum
{
	IW_IMAGE_ANIMATE = 0x01,
	IW_IMAGE_LOOP = 0x02,
	IW_IMAGE_HAS_ERROR = 0x04,
	IW_IMAGE_HAS_IPTC = 0x08,
	IW_IMAGE_HAS_XMP = 0x10,
	IW_IMAGE_HAS_EXIF = 0x20,
	IW_IMAGE_HAS_ICC = 0x40
};

/* Byte k of a pixel word: iw_b0 is the legacy's GetR, iw_b1 GetG, iw_b2 GetB and iw_b3 GetA. */
static inline uint8_t iw_b0(uint32_t w)
{
	return (uint8_t)w;
}
static inline uint8_t iw_b1(uint32_t w)
{
	return (uint8_t)(w >> 8);
}
static inline uint8_t iw_b2(uint32_t w)
{
	return (uint8_t)(w >> 16);
}
static inline uint8_t iw_b3(uint32_t w)
{
	return (uint8_t)(w >> 24);
}
/* A pixel word from its four bytes (the legacy's RGBA, which truncates each byte). */
static inline uint32_t iw_word(uint32_t b0, uint32_t b1, uint32_t b2, uint32_t b3)
{
	return (b0 & 0xFFu) | ((b1 & 0xFFu) << 8) | ((b2 & 0xFFu) << 16) | ((b3 & 0xFFu) << 24);
}

/* A value clamped to a byte (the legacy's ByteClamp). */
static inline uint8_t iw_byte_clamp(int32_t n)
{
	return n > 255 ? 255 : n < 0 ? 0 : (uint8_t)n;
}

/* The legacy's SaturateRGBA: four clamped bytes as a word. */
static inline uint32_t iw_saturate_word(int32_t b0, int32_t b1, int32_t b2, int32_t b3)
{
	return iw_word(iw_byte_clamp(b0), iw_byte_clamp(b1), iw_byte_clamp(b2), iw_byte_clamp(b3));
}

/* The 16-bit pixels of the 555 and 565 formats as words with alpha 0xFF, and back. The 888 side is the legacy's
   RGB555to888 and RGB565to888 (plain shifts, no bit replication); the packing side is RGB888to555 and RGB888to565, which
   truncate. */
static inline uint32_t iw_word_from_555(uint32_t v)
{
	return ((v & 0x001Fu) << 3) | ((v & 0x03E0u) << 6) | ((v & 0x7C00u) << 9) | 0xFF000000u;
}
static inline uint32_t iw_word_from_565(uint32_t v)
{
	return ((v & 0x001Fu) << 3) | ((v & 0x07E0u) << 5) | ((v & 0xF800u) << 8) | 0xFF000000u;
}
static inline uint16_t iw_555_from_word(uint32_t w)
{
	return (uint16_t)(((w & 0x000000F8u) >> 3) | ((w & 0x0000F800u) >> 6) | ((w & 0x00F80000u) >> 9));
}
static inline uint16_t iw_565_from_word(uint32_t w)
{
	return (uint16_t)(((w & 0x000000F8u) >> 3) | ((w & 0x0000FC00u) >> 5) | ((w & 0x00F80000u) >> 8));
}

/* Storage bits per pixel (the legacy's ToStorageBpp), palette entries (NumberOfPaletteEntries) and the format tests. */
static inline uint32_t iw_pixel_bits(iw_pixel_format format)
{
	static const uint32_t bits[IW_PF_COUNT] = {1, 2, 4, 8, 8, 8, 16, 16, 24, 32, 32};
	return bits[format];
}
static inline uint32_t iw_palette_entries(iw_pixel_format format)
{
	switch (format)
	{
	case IW_PF_PALETTE1: return 2;
	case IW_PF_PALETTE2: return 4;
	case IW_PF_PALETTE4: return 16;
	case IW_PF_PALETTE8:
	case IW_PF_PALETTE8_ALPHA: return 256;
	default: return 0;
	}
}
static inline bool iw_format_has_alpha(iw_pixel_format format)
{
	return format == IW_PF_32_ALPHA || format == IW_PF_PALETTE8_ALPHA;
}

/* The bytes of a row of width pixels in format, padded to a DWORD (the legacy's CalcStorageWidth). False when the width is
   not positive or the row does not fit a uint32_t. */
bool iw_storage_width(iw_pixel_format format, int32_t width, uint32_t* stride);

/* ---- Pages and images ---------------------------------------------------------------------------------------------- */

/* The largest bitmap a page may hold, in bytes: the legacy's 1 GiB page ceiling (kMaxPageBytes). */
#define IW_PAGE_MAX_BYTES (UINT64_C(1) << 30)

/* One frame or page. Its rows are bottom-up: row y (0 at the top) starts at bits + stride * (height - 1 - y). The page
   owns nothing; the arena of its image (or of the caller's scratch) owns its bitmap and palette. */
typedef struct iw_page
{
	iw_pixel_format format;
	int32_t
		left; /* the page's rectangle as the legacy's GetPageRect; pages are made at the origin unless a decoder says */
	int32_t top;
	int32_t width;
	int32_t height;
	uint32_t stride;      /* bytes per row, from iw_storage_width */
	uint8_t* bits;        /* stride * height bytes, bottom row first */
	size_t bits_len;      /* stride * height */
	uint32_t* palette;    /* iw_palette_entries(format) words, in memory order (byte 0 first), or null */
	uint32_t flags;       /* IW_PAGE_* */
	uint32_t background;  /* a Windows COLORREF: what an alpha page is drawn over, when IW_PAGE_HAS_BACKGROUND */
	uint32_t transparent; /* the palette index that is transparent, when IW_PAGE_HAS_TRANSPARENT */
	uint32_t time_delay_ms;
} iw_page;

/* A decoded image: its pages, the size and orientation the file states, and the metadata copies of the save. The pages,
   palettes and bytes are all in one arena, freed whole by iw_image_free. */
typedef struct iw_image
{
	iw_arena arena;
	uint32_t flags;       /* IW_IMAGE_* */
	uint32_t orientation; /* EXIF orientation 1 to 8; 1 once the pixels are upright */
	int32_t width;        /* the first page's size, after orientation */
	int32_t height;
	int32_t original_width; /* the size the file states, before orientation was applied */
	int32_t original_height;
	iw_pixel_format original_format; /* the file's own format as its loader reports it (the legacy's OriginalBpp) */
	int32_t x_pels_per_meter;        /* 2834 (72 dpi) when the file says nothing */
	int32_t y_pels_per_meter;
	iw_page* pages;
	uint32_t page_count;
	iw_string loader_key;   /* the loader that read the image: "JPG", "PNG", ... */
	iw_view_u8 raw_bytes;   /* the untouched file, kept for JPEG and PNG so a lossless save can use it; else empty */
	iw_view_u8 metadata[8]; /* copies of the file's metadata blocks, by the kind iw_codec.h names */
} iw_image;

/* An empty image with a growable arena. original_format starts as IW_PF_24, the legacy's PixelFormat default: a loader that
   sets nothing leaves the image at 24-bit. */
void iw_image_init(iw_image* image);
/* Gives an image built page by page the first page's size, as a loaded image has: width and height, and the stated size
   when none is set. */
void iw_image_size_from_pages(iw_image* image);
/* Frees the arena: every page, palette and byte of the image. */
void iw_image_free(iw_image* image);
/* A deep copy of src into dst, which must be initialised, in dst's arena. */
iw_status iw_image_copy(iw_image* dst, const iw_image* src);
/* A page of format, width x height at (left, top), with a zeroed bitmap and its palette and background set as the legacy's
   CreatePage sets them (background 0xFFFFFFFF, a black and white table for one bit, grey ramps otherwise). Its bitmap and
   palette are in arena. IW_FAILED for a size that is not positive, IW_RESOURCE_LIMIT when the bitmap would pass the 1 GiB
   page limit or the arena refuses it. */
iw_status iw_page_alloc(iw_arena* arena, iw_pixel_format format, int32_t left, int32_t top, int32_t width,
                        int32_t height, iw_page* out);
/* Appends a copy of page to image (its bitmap is not copied again: the page's storage must already be in the image's
   arena, or the caller's responsibility). The page array grows in the image's arena. */
iw_status iw_image_append_page(iw_image* image, const iw_page* page);

/* The pointer to row y of a page (0 at the top). */
static inline uint8_t* iw_page_row(const iw_page* page, int32_t y)
{
	IW_CHECK(y >= 0 && y < page->height);
	return page->bits + (size_t)page->stride * (size_t)(page->height - 1 - y);
}

/* The page's disposal method, 0 to 2 (the legacy's GetDisposalMethod). */
static inline uint32_t iw_page_disposal(const iw_page* page)
{
	return (page->flags & IW_PAGE_DISPOSAL_MASK) >> 8;
}

/* ---- Pixel rows (the legacy's SurfaceLock and PixelTraits) ----------------------------------------------------------- */

/* Pixel words of count pixels of row y from x, as the legacy's GetLine: palette formats give their indices (the palette is
   not applied), 555, 565 and 24-bit give words with alpha 0xFF, IW_PF_32 gives alpha 0xFF (its fourth byte is not
   alpha), and IW_PF_32_ALPHA gives its own words. out holds count words. */
void iw_page_get_line(const iw_page* page, int32_t y, int32_t x, int32_t count, uint32_t* out);
/* SetLine, the inverse of iw_page_get_line: palette indices are masked to the format's bits (PF1 stores any nonzero index
   as 1), 555 and 565 truncate, 24-bit drops alpha, IW_PF_32 stores the word as it is. */
void iw_page_set_line(iw_page* page, int32_t y, int32_t x, int32_t count, const uint32_t* in);
/* RenderLine: GetLine with the palette applied, then, for an alpha format, composited over the page's background, and for
   an opaque format given alpha 0xFF. out holds count words. Histograms and the draw path read pages this way. */
void iw_page_render_line(const iw_page* page, int32_t y, int32_t x, int32_t count, uint32_t* out);
/* ReadStraightLine: GetLine with the palette applied and its alpha kept. The transparent index gets alpha 0, and an opaque
   palette gets alpha 0xFF. Resampling reads pages this way when they have alpha. */
void iw_page_read_straight_line(const iw_page* page, int32_t y, int32_t x, int32_t count, uint32_t* out);
/* Whether a page's pixels can be transparent: an alpha format, or a palette with a transparent index (the legacy's
   HasSourceAlpha). */
bool iw_page_has_source_alpha(const iw_page* page);

/* Premultiplied and straight alpha. iw_premultiply is the legacy's PremultiplyStraight and PremultiplyPixel (identical).
   iw_unpremultiply_straight is ImagingLock's UnpremultiplyStraight, and iw_unpremultiply_fixed the 16.16 UnpremultiplyPixel
   the filters use: the two round differently, so both are kept. */
uint32_t iw_premultiply(uint32_t w);
uint32_t iw_unpremultiply_straight(uint32_t w);
uint32_t iw_unpremultiply_fixed(uint32_t w);

/* ---- Fixed point, and the rounding of Windows' MulDiv -------------------------------------------------------------------- */

/* The SDK's MulDiv: number * numerator / denominator rounded half away from zero; -1 when the denominator is zero or the
   result does not fit an int32_t. The engine uses this, not the SDK, so a test can compare the two. */
int32_t iw_mul_div(int32_t number, int32_t numerator, int32_t denominator);
/* The legacy's DoubleToFixed: a 16.16 value, (int)(x * 65536 + 0.5). */
static inline int32_t iw_double_to_fixed(double value)
{
	return (int32_t)(value * 65536.0 + 0.5);
}
/* FixedToInt: the integer part, rounding down (an arithmetic shift). */
static inline int32_t iw_fixed_to_int(int32_t value)
{
	return (int32_t)((int64_t)value >> 16);
}
/* FixedDiv: value / divisor in 16.16, computed in 64 bits. */
static inline int32_t iw_fixed_div(int32_t value, int32_t divisor)
{
	return (int32_t)(((int64_t)value * 65536) / (int64_t)divisor);
}

/* The legacy's ChannelAverage (channelaverage.h): the mean of count samples, rounded by half a count when round is set and
   clamped to a byte; 0 when nothing was counted. */
static inline uint8_t iw_channel_average(uint32_t sum, uint32_t count, bool round)
{
	uint64_t value;

	if (count == 0) return 0;
	value = ((uint64_t)sum + (round ? count / 2 : 0)) / count;
	return value > 255 ? 255u : (uint8_t)value;
}

/* ---- Histograms ---------------------------------------------------------------------------------------------------- */

/* Counts of each byte of every pixel the picture shows (the legacy's GetHistogram reads each page as RenderLine does, so
   the alpha bytes are composited away). count[0] is byte 0 of the word (the legacy's "red"), count[1] byte 1 and count[2]
   byte 2. */
typedef struct iw_histogram
{
	uint32_t count[3][256];
	uint32_t max; /* the largest count in any of the three */
} iw_histogram;

void iw_image_histogram(const iw_image* image, iw_histogram* out);

/* ---- Scaling --------------------------------------------------------------------------------------------------------- */

/* The resize combo's filter indexes: 0 is the optimised path (the legacy's IW::Scale without a filter, which draws the page
   through the render path), and 1 to 16 are the kernels of ViewResizeDlg.h in order: Box Point, Box Large, Box Small,
   Triangle, Hermite, Hanning, Hamming, Blackman, Gaussian, Quadratic, Cubic, Catrom, Mitchell, Lanczos, Blackman Bessel,
   Blackman Sinc. */
#define IW_FILTER_COUNT 17

/* Scales a page into a new page of width x height at the origin, in arena (the legacy's IW::Scale). The output format is
   IW_PF_32_ALPHA when the source has alpha, else IW_PF_24. Failure texts are the legacy's, copied into error; a cancelled
   progress returns IW_CANCELLED. */
iw_status iw_scale_page(const iw_page* source, int32_t width, int32_t height, int32_t filter_index, iw_arena* arena,
                        iw_page* out, iw_progress progress, iw_error* error);
/* Draws source_rect of source into destination of canvas_page, through the render path of iw_draw_page (the legacy's
   RenderImage over a page lock). The canvas's clip is its own rectangle, and the drawn pixels are composited the legacy way
   when the source has alpha. scratch holds the row buffers and is restored before return. */
iw_status iw_render_to_page(iw_page* canvas_page, const iw_page* source, RECT destination, RECT source_rect,
                            iw_arena* scratch);

/* ---- Thumbnails and previews -------------------------------------------------------------------------------------- */

/* The two thumbnail pools of a folder (iw_folder.h), by the depth of the pixels they hold: 2 bytes a pixel (15-bit) and 4
   bytes (32-bit). */
typedef enum iw_thumb_pool
{
	IW_THUMB_POOL_555,
	IW_THUMB_POOL_32,
	IW_THUMB_POOL_COUNT
} iw_thumb_pool;

/* What a thumbnail is: the pool its slot comes from, the page format and size it has there, and the background an alpha
   page is drawn over. The pixels start at the slot's first byte. A palette picture that passes through keeps its palette
   in the slot, after its pixel rows: iw_thumb_palette_offset says where its words start. */
typedef struct iw_thumb_shape
{
	iw_thumb_pool pool;
	iw_pixel_format format;
	int32_t width;
	int32_t height;
	uint32_t stride;      /* iw_storage_width(format, width) */
	uint32_t flags;       /* IW_PAGE_HAS_BACKGROUND, when the picture has one, and the other kept flags */
	uint32_t background;  /* the Windows COLORREF it has */
	uint32_t transparent; /* the transparent palette index, for a palette picture that passes through */
} iw_thumb_shape;

/* Where a thumbnail's palette words start in its slot: after its pixel rows, on a 4-byte boundary. */
static inline size_t iw_thumb_palette_offset(const iw_thumb_shape* shape)
{
	return ((size_t)shape->stride * (size_t)shape->height + 3u) & ~(size_t)3u;
}

/* The request a thumbnail answers: a box (the thumbnail size setting) and the quality flag (legacy isHighQuality). */
typedef struct iw_thumb_request
{
	int32_t box_width;
	int32_t box_height;
	bool high_quality;
} iw_thumb_request;

/* The bytes of one pool's slot for a box: a row of the pool's depth (iw_thumb_row_bytes) times the box's height. */
static inline bool iw_thumb_row_bytes(iw_thumb_pool pool, int32_t width, size_t* bytes)
{
	uint32_t stride;
	if (pool >= IW_THUMB_POOL_COUNT) return false;
	if (pool == IW_THUMB_POOL_555)
	{
		if (!iw_storage_width(IW_PF_555, width, &stride)) return false;
	}
	else
	{
		if (!iw_storage_width(IW_PF_32_ALPHA, width, &stride)) return false;
	}
	*bytes = stride;
	return true;
}

/* Plans the thumbnail of the source's first page for a request: the pool, format, size and stride, without drawing. The
   format is the legacy's: a picture that is larger than the box is scaled to a 15-bit page (IW_PF_555) when opaque and not
   high quality, else to 32-bit (IW_PF_32, or IW_PF_32_ALPHA when the picture has alpha). A picture that fits the box keeps
   its format, palette and transparent index. Grey, 15-bit and 16-bit pictures take the 15-bit pool and the others the
   32-bit pool. A palette picture keeps its palette only when its slot holds its pixels and its palette, and any other
   palette picture, which a slot cannot hold that way, is expanded to 32-bit with the colours it displays. IW_FAILED for an
   empty image or a box that is not positive. */
iw_status iw_thumb_plan(const iw_image* source, const iw_thumb_request* request, iw_thumb_shape* shape,
                        iw_error* error);
/* Draws the planned thumbnail into slot: the pixel rows of the plan (stride * height bytes), then, for a palette picture,
   its palette at iw_thumb_palette_offset. scratch is restored before return. IW_RESOURCE_LIMIT when the slot is too
   small. */
iw_status iw_thumb_render(const iw_image* source, const iw_thumb_request* request, const iw_thumb_shape* shape,
                          iw_slice_u8 slot, iw_arena* scratch, iw_error* error);
/* The page a rendered slot holds, as a view over the slot: its bitmap is the pixel rows, and its palette, for a palette
   format, points into the slot at iw_thumb_palette_offset. */
iw_page iw_thumb_page(const iw_thumb_shape* shape, iw_slice_u8 slot);

/* A preview that fits a box (the legacy's CreatePreview): every page of source, thumbnailed into out, which must be
   initialised and gets its pages from its own arena. A picture that fits the box keeps its format, palette and transparent
   index whatever the format; a larger one is scaled as a thumbnail is. The box's ratio is taken from the picture with
   MulDiv on 0x8000, as the legacy does. Scratch memory is restored before return. */
iw_status iw_create_preview(const iw_image* source, int32_t box_width, int32_t box_height, bool high_quality,
                            iw_arena* scratch, iw_image* out, iw_error* error);

/* ---- Drawing ----------------------------------------------------------------------------------------------------- */

/* Paints a page into dc, inside destination (the legacy's DrawToDC). An opaque page is one StretchDIBits call with the
   HALFTONE rule when both axes shrink and the visible source is under 2,000,000 pixels, COLORONCOLOR otherwise. A page with
   alpha or a transparent index is composited, through the legacy's render path, over its background in a DIB of the clip
   box. The clip box of dc limits what is painted. */
void iw_draw_page(HDC dc, const iw_page* page, RECT destination);
void iw_draw_placeholder(HDC dc, const iw_page* page, RECT destination);
/* The first page of image, as iw_draw_page; nothing when the image has no page. */
void iw_draw_image(HDC dc, const iw_image* image, RECT destination);

/* ---- Geometry ---------------------------------------------------------------------------------------------------- */

/* Quarter turns of a page (the legacy's Rotate90, Rotate180 and Rotate270): 1 turns clockwise, 2 half a turn, 3 counter-
   clockwise. Each pixel moves by iw_pixel rotated_point's rule; the rows go through iw_page_get_line and iw_page_set_line,
   as the legacy does, so a 32-bit page's fourth byte reads as 0xFF afterwards. Any other count fails. out is allocated in
   arena and is the page's rotation (the palette is copied). */
iw_status iw_rotate_page(const iw_page* source, int32_t quarter_turns_clockwise, iw_arena* arena, iw_page* out);
/* Mirrors a page left and right (the legacy's MirrorLR, through the row helpers) or top and bottom (MirrorTB, a copy of the
   rows). */
iw_status iw_mirror_page(const iw_page* source, bool left_right, iw_arena* arena, iw_page* out);

/* ---- Edits ------------------------------------------------------------------------------------------------------- */

/* A size in pixels (the legacy's CSize). Declared here, before the edit functions that take it. */
typedef struct iw_size
{
	int32_t cx;
	int32_t cy;
} iw_size;

/* The edit view's values, as the legacy's ImageEdits. Ranges: colour -100 to 100; straighten -450 to 450 (tenths of a
   degree); perspective -100 to 100; rotate 0 to 3 quarter turns clockwise. An empty crop means the whole picture. */
typedef struct iw_edits
{
	int32_t vibrance;
	int32_t darks;
	int32_t midtones;
	int32_t lights;
	int32_t contrast;
	int32_t brightness;
	int32_t saturation;
	int32_t temperature;
	int32_t tint;
	int32_t straighten;
	int32_t perspective_h;
	int32_t perspective_v;
	int32_t rotate;
	RECT crop; /* in transformed pixels (the size iw_edit_transformed_size gives) */
} iw_edits;

/* The whole stack: geometry (rotate, warp, crop), then colour, in the legacy's order. out is initialised by the caller and
   receives the pages in its own arena; scratch holds the intermediate pictures and is restored before return. */
iw_status iw_apply_edits(const iw_image* source, const iw_edits* edits, iw_arena* scratch, iw_image* out,
                         iw_error* error);
/* Geometry only (ApplyEditGeometry): rotate, then warp for straighten and perspective, then crop. */
iw_status iw_apply_edit_geometry(const iw_image* source, const iw_edits* edits, iw_arena* scratch, iw_image* out,
                                 iw_error* error);
/* Colour only (ApplyEditColor): the tone and colour values on the picture as it is. */
iw_status iw_apply_edit_colour(const iw_image* source, const iw_edits* edits, iw_arena* scratch, iw_image* out,
                               iw_error* error);
/* The size the edits give before the crop (ImageEdits::TransformedSize) for a source of this size. */
iw_size iw_edit_transformed_size(const iw_edits* edits, iw_size source);
/* The largest rectangle the crop may cover for a source of this size (ImageEdits::CropBounds). */
RECT iw_edit_crop_bounds(const iw_edits* edits, iw_size source);
/* Sets the colour values to what the picture's histogram calls for (AutoColor). */
void iw_auto_colour(const iw_image* source, iw_edits* edits);
/* Sets straighten to the dominant near-horizontal or near-vertical edge angle of the picture (AutoStraighten). */
void iw_auto_straighten(const iw_image* source, iw_edits* edits);
/* Turns the picture upright from its EXIF orientation, for the pixel side of the legacy's FixOrientation: 2 mirrors left and
   right, 3 turns half a turn, 4 mirrors top and bottom, 5 and 7 turn a quarter and mirror, 6 turns a quarter clockwise and
   8 a quarter counter-clockwise. 5 to 8 swap the original size, and the orientation becomes 1. Metadata is not touched. */
iw_status iw_image_upright(iw_image* image, iw_arena* scratch, iw_error* error);

/* ---- Layout and zoom --------------------------------------------------------------------------------------------- */

/* The largest copy of source that fits bounds, centred: scale = min(bounds / source) in double, each side lround-ed, and a
   side at least 1 (the legacy's fit_centered). An empty source or bounds gives an empty rectangle at bounds' origin. */
RECT iw_fit_centered(iw_size source, RECT bounds);
/* The rectangle a picture of source takes inside bounds, never enlarged past 100 percent (the legacy's FitToRect): scale_out
   receives the factor, at most 1.0, and the rectangle is centred, each side rounded to an integer and at least 1. An empty
   source or bounds gives an empty rectangle and scale 1. */
RECT iw_fit_to_rect(iw_size source, RECT bounds, double* scale_out);
/* Packs up to 24 cells of dims into bounds with the legacy's golden-ratio weights (layout_collage). The first min(count, 24)
   rectangles go to cells, and the number written is returned. */
size_t iw_layout_collage(const iw_size* dims, size_t count, RECT bounds, RECT* cells);

/* The zoom mode and its percentage (the legacy's class Scale in ViewScale.h). Percentages are 1 to 1000. Scale values are
   16.16: 65536 is 100 percent. */
typedef enum iw_zoom_mode
{
	IW_ZOOM_FIT,
	IW_ZOOM_FILL,
	IW_ZOOM_UP,
	IW_ZOOM_DOWN,
	IW_ZOOM_NORMAL
} iw_zoom_mode;

typedef struct iw_zoom
{
	iw_zoom_mode mode;
	int32_t percent;
} iw_zoom;

#define IW_ZOOM_ONE 65536

/* Normal at 100 percent. */
void iw_zoom_init(iw_zoom* zoom);
/* A mode other than normal sets the percentage to 100, as the legacy's SetScale(ScaleMode) does. */
void iw_zoom_set_mode(iw_zoom* zoom, iw_zoom_mode mode);
/* Normal at a percentage, clamped to 1 to 1000. */
void iw_zoom_set_percent(iw_zoom* zoom, int32_t percent);
/* The 16.16 scale for a picture of in, shown in client (window for fill). */
int32_t iw_zoom_scale(const iw_zoom* zoom, iw_size in, iw_size client, iw_size window);
/* The shown size: in scaled by the scale, each side at least 1. */
iw_size iw_zoom_size(const iw_zoom* zoom, iw_size in, iw_size client, iw_size window);
/* The scale as a percentage (MulDiv(100, scale, 65536)). */
int32_t iw_zoom_percent_of(const iw_zoom* zoom, iw_size in, iw_size client, iw_size window);

/* ---- Shared helpers ------------------------------------------------------------------------------------------------ */

/* Sets an error's status and text, truncated to fit (UTF-8). */
void iw_error_set(iw_error* error, iw_status status, const char* text);
/* A progress callback that is absent or has not cancelled: the engine polls these between rows. */
bool iw_progress_cancelled(const iw_progress* progress);
void iw_progress_report(const iw_progress* progress, uint32_t done, uint32_t total);

#ifdef __cplusplus
}
#endif

#endif
