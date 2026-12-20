/* ImageWalker 2.0, 2.2 and 2.3 in C: the libfiles bridge (iw_codec.h, the bridge section).

   Documents are decoded into a page per frame, with the frame's rows written straight into the page's bitmap, turned to
   the page's bottom-up order. The budget is counted before each bitmap is allocated (the legacy's 1 GiB limits). Metadata
   blocks are copied into the image's arena, one per kind, the last one the file gives. Encoding works on a copy of the
   pages in top-down order, in one scratch allocation, and the bytes libfiles writes are copied into the caller's arena.
   Nothing here calls the C allocator: libfiles keeps its results in blocks, which are freed in the call that made them. */

#include "iw_codec.h"

#include "iw_app.h"

#include "libfiles/decode.h"
#include "libfiles/document.h"
#include "libfiles/encode.h"
#include "libfiles/exif.h"
#include "libfiles/pixels.h"
#include "libfiles/scan.h"

#include <string.h>

/* The legacy's working and retained budgets for a loaded document, and its page ceiling (kMaxPageBytes). */
#define IW_LF_BUDGET_BYTES (UINT64_C(1) << 30)
/* The default JFIF pels a picture states when its file says nothing (CameraSettings' default). */
#define IW_LF_DEFAULT_PELS 2834

static void* iw_dd_alloc_fn(void* ctx, size_t size)
{
	(void)ctx;
	return iw_mem_alloc_uninit(size);
}

static void iw_dd_free_fn(void* ctx, void* p, size_t size)
{
	(void)ctx;
	(void)size;
	iw_mem_free(p);
}

static const dd_allocator iw_dd_allocator_instance = {
	.alloc = iw_dd_alloc_fn,
	.free = iw_dd_free_fn,
	.ctx = NULL,
};

const dd_allocator* iw_dd_allocator(void)
{
	return &iw_dd_allocator_instance;
}

/* ---- Errors and statuses ------------------------------------------------------------------------------------------ */

static void iw_lf_set_error(iw_error* error, iw_status status, dd_string text)
{
	size_t n;

	if (error == NULL) return;
	error->status = status;
	n = text.len < sizeof error->text - 1 ? text.len : sizeof error->text - 1;
	if (n != 0) memcpy(error->text, text.p, n);
	error->text[n] = 0;
}

static void iw_lf_set_message(iw_error* error, iw_status status, const char* text)
{
	iw_lf_set_error(error, status, dd_string_cstr(text));
}

static iw_status iw_lf_status(dd_status status)
{
	switch (status)
	{
	case DD_OK: return IW_OK;
	case DD_UNSUPPORTED: return IW_UNSUPPORTED;
	case DD_MALFORMED: return IW_MALFORMED;
	case DD_TRUNCATED: return IW_TRUNCATED;
	case DD_TOO_LARGE:
	case DD_NO_MEMORY:
	case DD_LIMIT:
	case DD_REFUSED: return IW_RESOURCE_LIMIT;
	case DD_CANCELLED: return IW_CANCELLED;
	case DD_CHANGED: return IW_CHANGED;
	case DD_ACCESS_DENIED: return IW_ACCESS_DENIED;
	case DD_EXISTS: return IW_EXISTS;
	case DD_NOT_FOUND:
	case DD_INVALID_ARGUMENT:
	case DD_TOO_SMALL:
	case DD_IS_DIRECTORY:
	case DD_NOT_DIRECTORY:
	case DD_NOT_EMPTY:
	case DD_IO:
	case DD_TIMEOUT: return IW_FAILED;
	}
	return IW_FAILED;
}

/* The status and text a failed libfiles call gave in its own error argument. */
static void iw_lf_call_error(iw_error* error, dd_status status, const dd_error* lf)
{
	if (error == NULL) return;
	if (lf != NULL && lf->text[0] != 0)
	{
		iw_lf_set_error(error, iw_lf_status(status), dd_string_cstr(lf->text));
		return;
	}
	iw_lf_set_error(error, iw_lf_status(status), dd_status_name(status));
}

/* A UTF-8 warning from libfiles, logged as a wide line. The log writes nothing when it is not open. */
static void iw_lf_log_warning(dd_string text)
{
	iw_arena a;
	iw_wstring wide;

	iw_arena_init_growable(&a, 1024);
	wide = iw_utf8_to_wide(&a, (iw_string){text.p, text.len});
	if (wide.p != NULL) iw_log_warn(&app.log, wide);
	iw_arena_free(&a);
}

static void iw_lf_warning_cb(void* ctx, dd_string text)
{
	(void)ctx;
	iw_lf_log_warning(text);
}

/* ---- Formats and pixels --------------------------------------------------------------------------------------------- */

/* libfiles' storage numbers are the legacy's PixelFormat numbers, which iw_pixel_format keeps; the switch makes the
   correspondence explicit and refuses any other number. */
static bool iw_storage_to_format(lf_document_storage storage, iw_pixel_format* format)
{
	switch (storage)
	{
	case LF_DOCUMENT_STORAGE_INDEXED1: *format = IW_PF_PALETTE1; return true;
	case LF_DOCUMENT_STORAGE_INDEXED2: *format = IW_PF_PALETTE2; return true;
	case LF_DOCUMENT_STORAGE_INDEXED4: *format = IW_PF_PALETTE4; return true;
	case LF_DOCUMENT_STORAGE_INDEXED8: *format = IW_PF_PALETTE8; return true;
	case LF_DOCUMENT_STORAGE_INDEXED8_ALPHA: *format = IW_PF_PALETTE8_ALPHA; return true;
	case LF_DOCUMENT_STORAGE_GRAY8: *format = IW_PF_GRAY8; return true;
	case LF_DOCUMENT_STORAGE_BGR555: *format = IW_PF_555; return true;
	case LF_DOCUMENT_STORAGE_BGR565: *format = IW_PF_565; return true;
	case LF_DOCUMENT_STORAGE_BGR24: *format = IW_PF_24; return true;
	case LF_DOCUMENT_STORAGE_BGRX32: *format = IW_PF_32; return true;
	case LF_DOCUMENT_STORAGE_BGRA32: *format = IW_PF_32_ALPHA; return true;
	}
	return false;
}

static lf_document_storage iw_format_to_storage(iw_pixel_format format)
{
	switch (format)
	{
	case IW_PF_PALETTE1: return LF_DOCUMENT_STORAGE_INDEXED1;
	case IW_PF_PALETTE2: return LF_DOCUMENT_STORAGE_INDEXED2;
	case IW_PF_PALETTE4: return LF_DOCUMENT_STORAGE_INDEXED4;
	case IW_PF_PALETTE8: return LF_DOCUMENT_STORAGE_INDEXED8;
	case IW_PF_PALETTE8_ALPHA: return LF_DOCUMENT_STORAGE_INDEXED8_ALPHA;
	case IW_PF_GRAY8: return LF_DOCUMENT_STORAGE_GRAY8;
	case IW_PF_555: return LF_DOCUMENT_STORAGE_BGR555;
	case IW_PF_565: return LF_DOCUMENT_STORAGE_BGR565;
	case IW_PF_24: return LF_DOCUMENT_STORAGE_BGR24;
	case IW_PF_32: return LF_DOCUMENT_STORAGE_BGRX32;
	case IW_PF_32_ALPHA: return LF_DOCUMENT_STORAGE_BGRA32;
	case IW_PF_COUNT: break;
	}
	return LF_DOCUMENT_STORAGE_BGRA32;
}

/* The metadata kind a libfiles block is kept under. The source ICC profile is not kept: the image holds the profile the
   pixels are shown in, and the legacy never wrote it back. */
static bool iw_lf_kind_of(lf_document_metadata kind, iw_metadata_kind* out)
{
	switch (kind)
	{
	case LF_DOCUMENT_METADATA_EXIF: *out = IW_META_EXIF; return true;
	case LF_DOCUMENT_METADATA_IPTC: *out = IW_META_IPTC; return true;
	case LF_DOCUMENT_METADATA_XMP: *out = IW_META_XMP; return true;
	case LF_DOCUMENT_METADATA_ICC: *out = IW_META_ICC; return true;
	case LF_DOCUMENT_METADATA_PHOTOSHOP: *out = IW_META_PHOTOSHOP; return true;
	case LF_DOCUMENT_METADATA_PNG_TEXT: *out = IW_META_PNG_TEXT; return true;
	case LF_DOCUMENT_METADATA_AUTHOR: *out = IW_META_AUTHOR; return true;
	case LF_DOCUMENT_METADATA_COMMENT: *out = IW_META_COMMENT; return true;
	case LF_DOCUMENT_METADATA_SOURCE_ICC: break;
	}
	return false;
}

static uint32_t iw_flag_of_kind(iw_metadata_kind kind)
{
	switch (kind)
	{
	case IW_META_EXIF: return IW_IMAGE_HAS_EXIF;
	case IW_META_IPTC: return IW_IMAGE_HAS_IPTC;
	case IW_META_XMP: return IW_IMAGE_HAS_XMP;
	case IW_META_ICC: return IW_IMAGE_HAS_ICC;
	default: return 0;
	}
}

/* A copy of bytes in arena, as a view that keeps it, or false when the arena refuses. */
static bool iw_lf_keep(iw_arena* arena, dd_view_u8 bytes, iw_view_u8* out)
{
	iw_slice_u8 copy;

	*out = (iw_view_u8){NULL, 0};
	if (bytes.len == 0) return true;
	copy = iw_arena_bytes(arena, bytes.len);
	if (copy.p == NULL) return false;
	memcpy(copy.p, bytes.p, bytes.len);
	out->p = copy.p;
	out->len = copy.len;
	return true;
}

/* The orientation an EXIF block states, 1 to 8, from libfiles' summary: a block may carry the "Exif" signature first. */
static bool iw_lf_exif_orientation(dd_view_u8 block, uint16_t* orientation)
{
	uint8_t scratch_buf[2048];
	uint8_t pack_buf[4096];
	dd_arena scratch;
	dd_pack pack;
	const lf_exif_metadata* meta = NULL;
	bool ok = false;

	if (block.len >= 6 && memcmp(block.p, "Exif\0\0", 6) == 0)
	{
		block.p += 6;
		block.len -= 6;
	}
	dd_arena_init_growable_over(&scratch, dd_slice_of(scratch_buf, sizeof scratch_buf), iw_dd_allocator(), 4096);
	memset(&pack, 0, sizeof pack);
	pack.buffer = dd_slice_of(pack_buf, sizeof pack_buf);
	pack.alloc = iw_dd_allocator();
	if (lf_read_exif(block, &scratch, &pack, &meta, NULL) == DD_OK && meta != NULL)
	{
		if (meta->data.has_orientation && meta->data.orientation >= 1 && meta->data.orientation <= 8)
		{
			*orientation = (uint16_t)meta->data.orientation;
			ok = true;
		}
		if (pack.allocated) dd_block_free(&meta->block, pack.alloc);
	}
	dd_arena_free(&scratch);
	return ok;
}

/* Copies a metadata block into the image: one per kind, the last the file gives. Keeps the image's flags in step. */
static bool iw_lf_keep_metadata(iw_image* image, iw_metadata_kind kind, dd_view_u8 bytes)
{
	iw_view_u8 copy;

	if (!iw_lf_keep(&image->arena, bytes, &copy)) return false;
	image->metadata[kind] = copy;
	image->flags |= iw_flag_of_kind(kind);
	return true;
}

/* A page's pixels as BGRA32, top-down, in arena (the legacy's image_pixels: libfiles' copy_bgra over the page's rows). */
iw_status iw_lf_page_bgra(const iw_page* page, iw_arena* arena, uint32_t** pixels, iw_error* error)
{
	const size_t count = (size_t)page->width * (size_t)page->height;
	uint32_t* out = (uint32_t*)iw_arena_array(arena, count, sizeof(uint32_t), 4);
	lf_pixel_rows rows;
	dd_slice_u32 destination;
	dd_error lf;
	dd_status status;

	if (out == NULL) return IW_RESOURCE_LIMIT;
	rows.width = (uint32_t)page->width;
	rows.height = (uint32_t)page->height;
	rows.storage = iw_format_to_storage(page->format);
	rows.stride = page->stride;
	rows.bottom_up = true;
	rows.pixels.p = page->bits;
	rows.pixels.len = page->bits_len;
	rows.palette.p = page->palette;
	rows.palette.len = page->palette != NULL ? iw_palette_entries(page->format) : 0;
	rows.has_transparent = (page->flags & IW_PAGE_HAS_TRANSPARENT) != 0;
	rows.transparent = page->transparent;
	destination.p = out;
	destination.len = count;
	memset(&lf, 0, sizeof lf);
	status = lf_copy_bgra(&rows, destination, (size_t)page->width, false, &lf);
	if (status != DD_OK)
	{
		iw_lf_call_error(error, status, &lf);
		return IW_MALFORMED;
	}
	*pixels = out;
	return IW_OK;
}

/* ---- Decoding a document ---------------------------------------------------------------------------------------------- */

typedef struct iw_lf_decode
{
	iw_image* image;
	iw_progress progress;
	uint64_t retained; /* the bitmap bytes of the pages kept, against IW_LF_BUDGET_BYTES */
	bool refused;      /* a page was refused by the budget or by the sink */
	bool failed;       /* an allocation failed or a frame broke the rules of its format */
	const char* fault; /* the message for a failure, when there is one */
	bool has_orientation;
	uint16_t orientation;
} iw_lf_decode;

static bool iw_lf_begin_frame(void* ctx, const lf_document_frame* frame)
{
	iw_lf_decode* d = (iw_lf_decode*)ctx;
	iw_pixel_format format;
	uint32_t stride;
	uint64_t bytes;
	iw_page page;
	iw_status status;
	uint32_t entries;
	uint32_t i;

	if (!iw_storage_to_format(frame->storage, &format))
	{
		d->failed = true;
		d->fault = "Invalid decoded pixel format.";
		return false;
	}
	if (frame->palette.len > 256)
	{
		d->failed = true;
		d->fault = "Invalid decoded palette.";
		return false;
	}
	if (frame->width == 0 || frame->height == 0 || frame->width > INT32_MAX || frame->height > INT32_MAX ||
	    !iw_storage_width(format, (int32_t)frame->width, &stride))
	{
		d->refused = true;
		return false;
	}
	bytes = (uint64_t)stride * frame->height;
	if (bytes > IW_LF_BUDGET_BYTES - d->retained)
	{
		d->refused = true;
		return false;
	}
	status = iw_page_alloc(&d->image->arena, format, frame->left, frame->top, (int32_t)frame->width,
	                       (int32_t)frame->height, &page);
	if (status == IW_RESOURCE_LIMIT)
	{
		d->refused = true;
		return false;
	}
	if (status != IW_OK)
	{
		d->failed = true;
		return false;
	}
	entries = iw_palette_entries(format);
	if (page.palette != NULL)
		for (i = 0; i < entries && i < frame->palette.len; ++i) page.palette[i] = frame->palette.p[i];
	if (iw_image_append_page(d->image, &page) != IW_OK)
	{
		d->failed = true;
		return false;
	}
	d->retained += bytes;
	return true;
}

/* The page the last frame began, which rows and the frame's end address. */
static iw_page* iw_lf_current(iw_lf_decode* d)
{
	if (d->image->page_count == 0) return NULL;
	return &d->image->pages[d->image->page_count - 1];
}

static void iw_lf_row(void* ctx, uint32_t y, dd_view_u8 bytes)
{
	iw_lf_decode* d = (iw_lf_decode*)ctx;
	iw_page* page = iw_lf_current(d);
	size_t n;

	if (page == NULL || y >= (uint32_t)page->height || bytes.p == NULL) return;
	n = bytes.len < page->stride ? bytes.len : page->stride;
	memcpy(iw_page_row(page, (int32_t)y), bytes.p, n);
}

static void iw_lf_end_frame(void* ctx, const lf_document_frame* frame)
{
	iw_page* page = iw_lf_current((iw_lf_decode*)ctx);

	if (page == NULL) return;
	if (frame->has_transparent)
	{
		page->flags |= IW_PAGE_HAS_TRANSPARENT;
		page->transparent = frame->transparent;
	}
	if (frame->has_background)
	{
		page->flags |= IW_PAGE_HAS_BACKGROUND;
		page->background = frame->background;
	}
	if (frame->has_delay_ms)
	{
		page->flags |= IW_PAGE_HAS_TIME_DELAY;
		page->time_delay_ms = frame->delay_ms;
	}
	if (frame->has_disposal) page->flags = (page->flags & ~IW_PAGE_DISPOSAL_MASK) | ((frame->disposal & 3u) << 8);
}

static void iw_lf_metadata(void* ctx, lf_document_metadata kind, dd_view_u8 bytes)
{
	iw_lf_decode* d = (iw_lf_decode*)ctx;
	iw_metadata_kind target;

	if (!iw_lf_kind_of(kind, &target)) return;
	if (target == IW_META_EXIF)
	{
		uint16_t orientation;
		if (iw_lf_exif_orientation(bytes, &orientation))
		{
			d->has_orientation = true;
			d->orientation = orientation;
		}
	}
	if (!iw_lf_keep_metadata(d->image, target, bytes))
	{
		d->failed = true;
		d->fault = "Not enough memory to read the image.";
	}
}

static void iw_lf_metadata_complete(void* ctx)
{
	(void)ctx;
}

static bool iw_lf_cancelled(void* ctx)
{
	return iw_progress_cancelled(&((iw_lf_decode*)ctx)->progress);
}

static void iw_lf_progress(void* ctx, uint32_t current, uint32_t total)
{
	iw_progress_report(&((iw_lf_decode*)ctx)->progress, current, total);
}

/* The message and status a decode that did not succeed reports, as the legacy's read_libfiles_document words them. */
static iw_status iw_lf_decode_failure(dd_status status, const dd_error* lf, iw_error* error)
{
	if (status == DD_CANCELLED)
	{
		iw_lf_set_message(error, IW_CANCELLED, "Canceled!");
		return IW_CANCELLED;
	}
	if (status == DD_REFUSED)
	{
		iw_lf_set_message(error, IW_RESOURCE_LIMIT, "The decoded image exceeds the destination limit.");
		return IW_RESOURCE_LIMIT;
	}
	if (status == DD_LIMIT || status == DD_NO_MEMORY || status == DD_TOO_LARGE)
	{
		iw_lf_call_error(error, status, lf);
		return IW_RESOURCE_LIMIT;
	}
	iw_lf_call_error(error, status, lf);
	return status == DD_TRUNCATED ? IW_TRUNCATED : IW_MALFORMED;
}

iw_status iw_lf_decode_document(const dd_file_reader* input, lf_image_format format, iw_progress progress, iw_image* image,
                                iw_error* error)
{
	iw_lf_decode d;
	lf_document_sink sink;
	lf_document_options options;
	lf_document_outcome outcome;
	dd_error lf;
	dd_status status;
	iw_status out;

	memset(&d, 0, sizeof d);
	d.image = image;
	d.progress = progress;
	sink.ctx = &d;
	sink.begin_frame = iw_lf_begin_frame;
	sink.row = iw_lf_row;
	sink.end_frame = iw_lf_end_frame;
	sink.metadata = iw_lf_metadata;
	sink.metadata_complete = iw_lf_metadata_complete;
	sink.cancelled = iw_lf_cancelled;
	sink.progress = iw_lf_progress;
	sink.warning = iw_lf_warning_cb;

	options = lf_document_options_default();
	options.pixels = true;
	options.maximum_working_bytes = IW_LF_BUDGET_BYTES;
	options.legacy_tiff_storage = format == LF_IMAGE_FORMAT_TIFF;

	memset(&outcome, 0, sizeof outcome);
	memset(&lf, 0, sizeof lf);
	status = lf_decode_document(input, format, &options, iw_dd_allocator(), NULL, &sink, &outcome, &lf);
	if (status != DD_OK)
	{
		out = iw_lf_decode_failure(status, &lf, error);
		return out;
	}
	iw_pixel_format original_format = IW_PF_24;
	if (format != LF_IMAGE_FORMAT_WPG && !iw_storage_to_format(outcome.info.storage, &original_format))
	{
		iw_lf_set_message(error, IW_MALFORMED, "Invalid decoded pixel format.");
		return IW_MALFORMED;
	}
	if (d.failed)
	{
		iw_lf_set_message(error, IW_FAILED, d.fault != NULL ? d.fault : "Not enough memory to read the image.");
		return IW_FAILED;
	}
	if (d.refused)
	{
		iw_lf_set_message(error, IW_RESOURCE_LIMIT, "The decoded image exceeds the destination limit.");
		return IW_RESOURCE_LIMIT;
	}
	if (image->page_count == 0)
	{
		iw_lf_set_message(error, IW_MALFORMED, "The file holds no complete frame.");
		return IW_MALFORMED;
	}
	/* The facts the legacy's camera settings held: the size the file states, its pels (the default when it states none)
	   and the orientation its EXIF gives. */
	image->width = image->pages[0].width;
	image->height = image->pages[0].height;
	image->original_width = image->width;
	image->original_height = image->height;
	image->original_format = original_format;
	image->orientation = d.has_orientation ? d.orientation : 1;
	if (format == LF_IMAGE_FORMAT_GIF) image->flags |= IW_IMAGE_ANIMATE;
	return IW_OK;
}

/* ---- Still WebP decoding ----------------------------------------------------------------------------------------- */

typedef struct iw_lf_still
{
	iw_arena* pixels; /* the decoder's frame, top-down, in the call's scratch arena */
	uint8_t* data;
	uint32_t width;
	uint32_t height;
	uint32_t stride;
	dd_pixel_format format;
	bool allocated;
	bool jpeg_preview;
	iw_progress progress;
} iw_lf_still;

static dd_image_slice iw_lf_still_allocate(void* ctx, const lf_frame_info* frame)
{
	iw_lf_still* s = (iw_lf_still*)ctx;
	dd_image_slice none = {0};
	size_t bytes;

	/* The full JPEG path keeps the compressed bytes and performs the legacy lossless orientation transform. */
	if (s->jpeg_preview &&
	    (frame->scale_denominator <= 1 || frame->orientation >= 2 || frame->format != DD_PIXEL_BGRX8))
		return none;
	if (frame->width == 0 || frame->height == 0 || frame->width > INT32_MAX / 4 ||
	    frame->height > SIZE_MAX / ((size_t)frame->width * 4u))
		return none;
	s->width = frame->width;
	s->height = frame->height;
	s->stride = frame->width * 4u;
	s->format = frame->format;
	bytes = (size_t)s->stride * frame->height;
	s->data = (uint8_t*)iw_arena_alloc_uninit(s->pixels, bytes, 4);
	if (s->data == NULL) return none;
	s->allocated = true;
	none.pixels = s->data;
	none.stride = (ptrdiff_t)s->stride;
	none.width = (int32_t)frame->width;
	none.height = (int32_t)frame->height;
	none.format = frame->format;
	return none;
}

static bool iw_lf_still_cancelled(void* ctx)
{
	return iw_progress_cancelled(&((iw_lf_still*)ctx)->progress);
}

iw_status iw_lf_decode_webp(const dd_file_reader* input, iw_progress progress, iw_image* image, iw_error* error)
{
	iw_arena scratch;
	iw_lf_still s;
	lf_image_sink sink;
	lf_decode_options options;
	lf_decode_outcome outcome;
	dd_error lf;
	dd_status status;
	iw_page page;
	iw_status out;
	uint32_t y;

	iw_arena_init_growable(&scratch, 64 * 1024);
	memset(&s, 0, sizeof s);
	s.pixels = &scratch;
	s.progress = progress;
	memset(&sink, 0, sizeof sink);
	sink.ctx = &s;
	sink.allocate = iw_lf_still_allocate;
	sink.cancelled = iw_lf_still_cancelled;
	sink.warning = iw_lf_warning_cb;
	options = lf_decode_options_default();
	memset(&outcome, 0, sizeof outcome);
	memset(&lf, 0, sizeof lf);
	status = lf_decode(input, &options, iw_dd_allocator(), NULL, &sink, &outcome, &lf);
	if (status != DD_OK || !s.allocated)
	{
		if (status == DD_CANCELLED)
		{
			iw_lf_set_message(error, IW_CANCELLED, "Image decoding was cancelled.");
			out = IW_CANCELLED;
		}
		else if (status == DD_REFUSED)
		{
			iw_lf_set_message(error, IW_RESOURCE_LIMIT, "The decoded image exceeds the destination limit.");
			out = IW_RESOURCE_LIMIT;
		}
		else
		{
			iw_lf_call_error(error, status, &lf);
			out = status == DD_TRUNCATED ? IW_TRUNCATED : IW_MALFORMED;
		}
		iw_arena_free(&scratch);
		return out;
	}
	image->orientation = outcome.frame.orientation >= 1 && outcome.frame.orientation <= 8
	                         ? outcome.frame.orientation
	                         : 1;
	out = iw_page_alloc(&image->arena, IW_PF_32_ALPHA, 0, 0, (int32_t)s.width, (int32_t)s.height, &page);
	if (out == IW_OK)
	{
		for (y = 0; y < s.height; ++y)
		{
			uint8_t* row = iw_page_row(&page, (int32_t)y);
			const uint8_t* source = s.data + (size_t)y * s.stride;
			memcpy(row, source, s.stride);
			if (s.format == DD_PIXEL_BGRX8)
			{
				uint32_t x;
				for (x = 0; x < s.width; ++x) row[x * 4u + 3u] = 0xFF;
			}
		}
		out = iw_image_append_page(image, &page);
	}
	if (out == IW_OK)
	{
		const uint32_t original_width = outcome.frame.source_width;
		const uint32_t original_height = outcome.frame.source_height;
		image->width = (int32_t)s.width;
		image->height = (int32_t)s.height;
		image->original_width = original_width != 0 ? (int32_t)original_width : image->width;
		image->original_height = original_height != 0 ? (int32_t)original_height : image->height;
		image->original_format = IW_PF_32_ALPHA;
		image->x_pels_per_meter = IW_LF_DEFAULT_PELS;
		image->y_pels_per_meter = IW_LF_DEFAULT_PELS;
	}
	else
	{
		iw_lf_set_message(error, out, "Not enough memory to read the image.");
	}
	iw_arena_free(&scratch);
	return out;
}

bool iw_lf_preview_jpeg(const dd_file_reader* input, iw_size target, iw_progress progress, iw_image* image)
{
	iw_arena scratch;
	iw_arena_init_growable(&scratch, 64 * 1024);
	iw_lf_still still = {.pixels = &scratch, .jpeg_preview = true, .progress = progress};
	const lf_image_sink pixels = {.ctx = &still,
	                              .allocate = iw_lf_still_allocate,
	                              .cancelled = iw_lf_still_cancelled,
	                              .warning = iw_lf_warning_cb};
	lf_decode_options options = lf_decode_options_default();
	options.source_format = LF_IMAGE_FORMAT_JPEG;
	options.target_width = (uint32_t)target.cx;
	options.target_height = (uint32_t)target.cy;
	options.fit_within_target = true;
	lf_decode_outcome raster;
	dd_status status = lf_decode(input, &options, iw_dd_allocator(), NULL, &pixels, &raster, NULL);
	bool ready = false;

	if (status == DD_OK && !raster.truncated && !iw_progress_cancelled(&progress))
	{
		iw_lf_decode metadata = {.image = image, .progress = progress};
		const lf_document_sink sink = {.ctx = &metadata,
		                               .begin_frame = iw_lf_begin_frame,
		                               .row = iw_lf_row,
		                               .metadata = iw_lf_metadata,
		                               .cancelled = iw_lf_cancelled};
		lf_document_options document = lf_document_options_default();
		lf_document_outcome info;
		iw_page page;
		document.pixels = false;
		document.maximum_working_bytes = IW_LF_BUDGET_BYTES;
		status = lf_decode_document(input, LF_IMAGE_FORMAT_JPEG, &document, iw_dd_allocator(), NULL, &sink, &info,
		                            NULL);
		if (status == DD_OK && !metadata.failed && iw_storage_to_format(info.info.storage, &image->original_format) &&
		    iw_page_alloc(&image->arena, IW_PF_32, 0, 0, (int32_t)still.width, (int32_t)still.height, &page) == IW_OK)
		{
			for (uint32_t y = 0; y < still.height; ++y)
				memcpy(iw_page_row(&page, (int32_t)y), still.data + (size_t)y * still.stride, still.stride);
			ready = iw_image_append_page(image, &page) == IW_OK;
			image->width = image->original_width = (int32_t)raster.frame.source_width;
			image->height = image->original_height = (int32_t)raster.frame.source_height;
			image->orientation = metadata.has_orientation ? metadata.orientation : 1;
		}
	}
	iw_arena_free(&scratch);
	return ready;
}

/* ---- Encoding -------------------------------------------------------------------------------------------------------- */

/* The arrangement of pages a native encoder gets: frames in top-down order, in one scratch allocation, with the metadata
   blocks the image holds. The palette of each frame is the page's own unless the caller replaces it. */
typedef struct iw_lf_draft
{
	lf_decoded_document document;
	lf_decoded_frame* frames;
	lf_decoded_metadata* metadata;
	size_t metadata_count;
} iw_lf_draft;

/* Fills the frames of image in scratch. A page's rows are copied in reverse, as libfiles keeps them top-down. */
static iw_status iw_lf_frames(const iw_image* image, iw_arena* scratch, iw_lf_draft* draft)
{
	size_t total = 0;
	uint8_t* bits;
	uint32_t i;
	size_t offset = 0;

	draft->frames = (lf_decoded_frame*)iw_arena_array(scratch, image->page_count, sizeof(lf_decoded_frame),
	                                                  _Alignof(lf_decoded_frame));
	if (draft->frames == NULL && image->page_count != 0) return IW_RESOURCE_LIMIT;
	for (i = 0; i < image->page_count; ++i) total += (size_t)image->pages[i].bits_len;
	bits = (uint8_t*)iw_arena_alloc_uninit(scratch, total, 4);
	if (bits == NULL && total != 0) return IW_RESOURCE_LIMIT;
	for (i = 0; i < image->page_count; ++i)
	{
		const iw_page* page = &image->pages[i];
		lf_decoded_frame* frame = &draft->frames[i];
		uint32_t y;

		frame->left = page->left;
		frame->top = page->top;
		frame->width = (uint32_t)page->width;
		frame->height = (uint32_t)page->height;
		frame->storage = iw_format_to_storage(page->format);
		frame->stride = page->stride;
		for (y = 0; y < (uint32_t)page->height; ++y)
			memcpy(bits + offset + (size_t)y * page->stride, iw_page_row(page, (int32_t)y), page->stride);
		frame->pixels.p = bits + offset;
		frame->pixels.len = page->bits_len;
		offset += page->bits_len;
		frame->palette.p = page->palette;
		frame->palette.len = page->palette != NULL ? iw_palette_entries(page->format) : 0;
		frame->has_transparent = (page->flags & IW_PAGE_HAS_TRANSPARENT) != 0;
		frame->transparent = page->transparent;
		frame->has_background = (page->flags & IW_PAGE_HAS_BACKGROUND) != 0;
		frame->background = page->background;
		frame->has_delay_ms = (page->flags & IW_PAGE_HAS_TIME_DELAY) != 0;
		frame->delay_ms = page->time_delay_ms;
		frame->has_disposal = iw_page_disposal(page) != 0;
		frame->disposal = iw_page_disposal(page);
	}
	return IW_OK;
}

/* The metadata kinds the encoders take, in the legacy's order for kinds that share a block: an IPTC block that begins
   "Photoshop 3.0" is a Photoshop resource block, as NativeCodec.h's metadata_kind decides. */
static iw_status iw_lf_metadata_list(const iw_image* image, iw_arena* scratch, iw_lf_draft* draft)
{
	static const iw_metadata_kind order[] = {IW_META_EXIF, IW_META_ICC,      IW_META_PHOTOSHOP, IW_META_IPTC,
	                                         IW_META_XMP,  IW_META_PNG_TEXT, IW_META_AUTHOR,    IW_META_COMMENT};
	size_t i;
	size_t count = 0;

	draft->metadata = (lf_decoded_metadata*)iw_arena_array(scratch, IW_META_COUNT, sizeof(lf_decoded_metadata),
	                                                       _Alignof(lf_decoded_metadata));
	if (draft->metadata == NULL) return IW_RESOURCE_LIMIT;
	for (i = 0; i < sizeof order / sizeof order[0]; ++i)
	{
		const iw_view_u8 bytes = image->metadata[order[i]];
		lf_document_metadata kind;

		if (bytes.len == 0) continue;
		switch (order[i])
		{
		case IW_META_EXIF: kind = LF_DOCUMENT_METADATA_EXIF; break;
		case IW_META_IPTC:
			kind = bytes.len >= 14 && memcmp(bytes.p, "Photoshop 3.0\0", 14) == 0 ? LF_DOCUMENT_METADATA_PHOTOSHOP
			                                                                      : LF_DOCUMENT_METADATA_IPTC;
			break;
		case IW_META_XMP: kind = LF_DOCUMENT_METADATA_XMP; break;
		case IW_META_ICC: kind = LF_DOCUMENT_METADATA_ICC; break;
		case IW_META_PHOTOSHOP: kind = LF_DOCUMENT_METADATA_PHOTOSHOP; break;
		case IW_META_PNG_TEXT: kind = LF_DOCUMENT_METADATA_PNG_TEXT; break;
		case IW_META_AUTHOR: kind = LF_DOCUMENT_METADATA_AUTHOR; break;
		case IW_META_COMMENT: kind = LF_DOCUMENT_METADATA_COMMENT; break;
		default: continue;
		}
		draft->metadata[count].kind = kind;
		draft->metadata[count].bytes.p = bytes.p;
		draft->metadata[count].bytes.len = bytes.len;
		++count;
	}
	draft->metadata_count = count;
	return IW_OK;
}

/* The GIF writer's palette rule: the transparent index is alpha 0, every other entry opaque (CLoadGif::Write and
   write_libfiles_document). The copy is made in scratch, so the image is left as it was. */
static void iw_lf_gif_palette(lf_decoded_frame* frame, iw_arena* scratch, iw_status* status)
{
	uint32_t* palette;
	size_t i;
	const bool transparent = frame->has_transparent;
	const uint32_t index = frame->transparent;

	if (frame->palette.len == 0) return;
	palette = (uint32_t*)iw_arena_array(scratch, frame->palette.len, sizeof(uint32_t), 4);
	if (palette == NULL)
	{
		*status = IW_RESOURCE_LIMIT;
		return;
	}
	for (i = 0; i < frame->palette.len; ++i)
		palette[i] = (frame->palette.p[i] & 0x00FFFFFFu) | ((transparent && index == i) ? 0u : 0xFF000000u);
	frame->palette.p = palette;
}

/* The gray8 frames a BMP or TIFF writer takes as 256-entry grey palettes (write_libfiles_document). */
static void iw_lf_grey_palette(lf_decoded_frame* frame, iw_arena* scratch, iw_status* status)
{
	uint32_t* palette;
	uint32_t i;

	palette = (uint32_t*)iw_arena_array(scratch, 256, sizeof(uint32_t), 4);
	if (palette == NULL)
	{
		*status = IW_RESOURCE_LIMIT;
		return;
	}
	for (i = 0; i < 256; ++i) palette[i] = 0xFF000000u | i * 0x010101u;
	frame->storage = LF_DOCUMENT_STORAGE_INDEXED8;
	frame->palette.p = palette;
	frame->palette.len = 256;
}

/* The bytes of a native encode's result, copied into arena, or the status and text the encode gave. */
static iw_status iw_lf_encode_status(dd_status lstatus, const dd_error* lf, iw_arena* arena, dd_view_u8 bytes,
                                     iw_view_u8* out, iw_error* error)
{
	if (lstatus != DD_OK)
	{
		if (lstatus == DD_CANCELLED)
		{
			iw_lf_set_message(error, IW_CANCELLED, "Image encoding was cancelled.");
			return IW_CANCELLED;
		}
		if (lstatus == DD_LIMIT || lstatus == DD_NO_MEMORY)
		{
			iw_lf_set_message(error, IW_RESOURCE_LIMIT, "Not enough memory to encode the image.");
			return IW_RESOURCE_LIMIT;
		}
		if (lstatus == DD_UNSUPPORTED)
		{
			iw_lf_set_message(error, IW_UNSUPPORTED, "The image storage is not representable in this format.");
			return IW_UNSUPPORTED;
		}
		iw_lf_call_error(error, lstatus, lf);
		return IW_FAILED;
	}
	if (!iw_lf_keep(arena, bytes, out))
	{
		iw_lf_set_message(error, IW_RESOURCE_LIMIT, "Not enough memory to encode the image.");
		return IW_RESOURCE_LIMIT;
	}
	return IW_OK;
}

static bool iw_lf_dd_progress_cb(void* ctx, uint64_t done, uint64_t total)
{
	const iw_progress* p = (const iw_progress*)ctx;
	if (iw_progress_cancelled(p)) return false;
	iw_progress_report(p, (uint32_t)done, (uint32_t)total);
	return !iw_progress_cancelled(p);
}

iw_status iw_lf_encode_document(const iw_image* image, lf_image_format format, const iw_codec_settings* settings,
                                iw_progress progress, iw_arena* arena, iw_view_u8* out, iw_error* error)
{
	iw_arena scratch;
	dd_arena out_arena;
	dd_memory_file mf;
	dd_file_writer writer;
	dd_progress dd_prog;
	lf_note_sink notes;
	iw_lf_draft draft;
	iw_status status = IW_OK;
	lf_document_encode_options options;
	dd_error lf;
	dd_status lstatus;
	uint32_t i;
	bool gif = format == LF_IMAGE_FORMAT_GIF;
	bool bmp_tiff = format == LF_IMAGE_FORMAT_BMP || format == LF_IMAGE_FORMAT_TIFF;

	if (image->page_count == 0)
	{
		iw_lf_set_message(error, IW_FAILED, "The image has no complete frame.");
		return IW_FAILED;
	}
	if (!lf_can_encode_document(format))
	{
		iw_lf_set_message(error, IW_UNSUPPORTED, "This native format is not available in libfiles.");
		return IW_UNSUPPORTED;
	}
	iw_arena_init_growable(&scratch, 256 * 1024);
	memset(&draft, 0, sizeof draft);
	status = iw_lf_frames(image, &scratch, &draft);
	if (status == IW_OK) status = iw_lf_metadata_list(image, &scratch, &draft);
	if (status != IW_OK)
	{
		iw_lf_set_message(error, status, "Not enough memory to prepare the image.");
		iw_arena_free(&scratch);
		return status;
	}

	if (format == LF_IMAGE_FORMAT_JPEG && image->pages[0].format != IW_PF_GRAY8 && image->pages[0].format != IW_PF_24 &&
	    image->pages[0].format != IW_PF_32 && image->pages[0].format != IW_PF_32_ALPHA)
	{
		uint32_t* pixels;
		lf_decoded_frame* frame = &draft.frames[0];

		if (image->page_count != 1)
		{
			iw_lf_set_message(error, IW_UNSUPPORTED, "JPEG output requires one image frame.");
			iw_arena_free(&scratch);
			return IW_UNSUPPORTED;
		}
		status = iw_lf_page_bgra(&image->pages[0], &scratch, &pixels, error);
		if (status != IW_OK)
		{
			iw_arena_free(&scratch);
			return status;
		}
		frame->left = 0;
		frame->top = 0;
		frame->stride = (size_t)image->pages[0].width * 4u;
		frame->pixels.p = (const uint8_t*)pixels;
		frame->pixels.len = frame->stride * image->pages[0].height;
		frame->storage = LF_DOCUMENT_STORAGE_BGRA32;
		frame->palette.p = NULL;
		frame->palette.len = 0;
		frame->has_transparent = false;
		frame->has_background = false;
		frame->has_delay_ms = false;
		frame->has_disposal = false;
		draft.document.info.storage = LF_DOCUMENT_STORAGE_BGRA32;
	}
	for (i = 0; gif && i < image->page_count; ++i) iw_lf_gif_palette(&draft.frames[i], &scratch, &status);
	for (i = 0; bmp_tiff && i < image->page_count; ++i)
		if (draft.frames[i].storage == LF_DOCUMENT_STORAGE_GRAY8)
			iw_lf_grey_palette(&draft.frames[i], &scratch, &status);
	if (status != IW_OK)
	{
		iw_lf_set_message(error, status, "Not enough memory to encode the image.");
		iw_arena_free(&scratch);
		return status;
	}

	draft.document.info.width = draft.frames[0].width;
	draft.document.info.height = draft.frames[0].height;
	draft.document.info.storage = draft.frames[0].storage;
	draft.document.info.bits_per_pixel = lf_storage_bits(draft.frames[0].storage);
	draft.document.info.has_resolution = image->x_pels_per_meter != 0 || image->y_pels_per_meter != 0;
	draft.document.info.pixels_per_meter_x = (uint32_t)image->x_pels_per_meter;
	draft.document.info.pixels_per_meter_y = (uint32_t)image->y_pels_per_meter;
	draft.document.info.frames = image->page_count;
	draft.document.frames.p = draft.frames;
	draft.document.frames.len = image->page_count;
	draft.document.metadata.p = (const lf_decoded_metadata*)draft.metadata;
	draft.document.metadata.len = draft.metadata_count;

	dd_prog.report = iw_lf_dd_progress_cb;
	dd_prog.ctx = &progress;
	notes.note = iw_lf_warning_cb;
	notes.ctx = NULL;

	options = lf_document_encode_options_default();
	options.quality = settings != NULL ? settings->quality : 75;
	options.progressive = settings != NULL && settings->progressive;
	options.optimize = settings != NULL && settings->optimize;
	options.legacy_compatibility = format == LF_IMAGE_FORMAT_JPEG || format == LF_IMAGE_FORMAT_TIFF;
	options.pixels_per_meter_x = (uint32_t)image->x_pels_per_meter;
	options.pixels_per_meter_y = (uint32_t)image->y_pels_per_meter;
	options.maximum_working_bytes = IW_LF_BUDGET_BYTES;
	options.progress = &dd_prog;

	dd_arena_init_growable(&out_arena, iw_dd_allocator(), 256 * 1024);
	dd_memory_file_growable(&mf, &out_arena);
	writer = dd_memory_file_writer(&mf);

	memset(&lf, 0, sizeof lf);
	lstatus = lf_encode_document(&draft.document, format, &options, iw_dd_allocator(), NULL, &writer, &notes, &lf);
	status = iw_lf_encode_status(lstatus, &lf, arena, dd_memory_file_bytes(&mf), out, error);
	dd_arena_free(&out_arena);
	iw_arena_free(&scratch);
	if (status == IW_OK && iw_progress_cancelled(&progress))
	{
		iw_lf_set_message(error, IW_CANCELLED, "Image encoding was cancelled.");
		status = IW_CANCELLED;
	}
	return status;
}

iw_status iw_lf_encode_webp(const iw_image* image, const iw_codec_settings* settings, iw_progress progress,
                            iw_arena* arena, iw_view_u8* out, iw_error* error)
{
	iw_arena scratch;
	dd_arena out_arena;
	dd_memory_file mf;
	dd_file_writer writer;
	lf_note_sink notes;
	uint32_t* pixels = NULL;
	iw_status status;
	dd_image_view view;
	lf_embedded_metadata none;
	lf_webp_options options;
	dd_error lf;
	dd_status lstatus;
	int quality = settings != NULL ? settings->quality : 75;

	iw_arena_init_growable(&scratch, 256 * 1024);
	if (iw_progress_cancelled(&progress))
	{
		iw_lf_set_message(error, IW_CANCELLED, "Image encoding was cancelled.");
		iw_arena_free(&scratch);
		return IW_CANCELLED;
	}
	status = iw_lf_page_bgra(&image->pages[0], &scratch, &pixels, error);
	if (status != IW_OK)
	{
		iw_arena_free(&scratch);
		return status;
	}
	memset(&view, 0, sizeof view);
	view.pixels = (const uint8_t*)pixels;
	view.stride = (ptrdiff_t)image->pages[0].width * 4;
	view.width = image->pages[0].width;
	view.height = image->pages[0].height;
	view.format = DD_PIXEL_BGRA8;
	view.orientation = DD_ORIENTATION_TOP_LEFT;
	memset(&none, 0, sizeof none);
	options = lf_webp_options_default();
	options.lossless = false;
	options.quality = quality < 1 ? 1 : quality > 100 ? 100 : quality;
	options.method = 4;
	options.exact = true;
	notes.note = iw_lf_warning_cb;
	notes.ctx = NULL;

	dd_arena_init_growable(&out_arena, iw_dd_allocator(), 64 * 1024);
	dd_memory_file_growable(&mf, &out_arena);
	writer = dd_memory_file_writer(&mf);

	memset(&lf, 0, sizeof lf);
	lstatus = lf_encode_webp(&view, &none, &options, iw_dd_allocator(), NULL, &writer, &notes, &lf);
	if (lstatus != DD_OK)
	{
		iw_lf_set_message(error, IW_FAILED, "The image could not be encoded as WebP.");
		dd_arena_free(&out_arena);
		iw_arena_free(&scratch);
		return IW_FAILED;
	}
	status = iw_lf_keep(arena, dd_memory_file_bytes(&mf), out) ? IW_OK : IW_RESOURCE_LIMIT;
	if (status != IW_OK) iw_lf_set_message(error, status, "Not enough memory to encode the image.");
	dd_arena_free(&out_arena);
	iw_arena_free(&scratch);
	return status;
}
