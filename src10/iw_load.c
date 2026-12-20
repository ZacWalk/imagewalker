#include "iw_app.h"

#include <libfiles/decode.h>
#include <libfiles/document.h>
#include <libfiles/identify.h>
#include <libfiles/result.h>
#include <libfiles/scan.h>

#include <inttypes.h>
#include <stdio.h>
#include <wchar.h>
#include <wincodec.h>

/* The memory a decode may use besides the picture (workingLimit), and the pixels a picture may hold (pixelLimit). */
static const uint64_t load_working_limit = UINT64_C(1) << 30;
static const uint64_t load_pixel_limit = (UINT64_C(256) << 20) / 4;
static const uint64_t load_thumbnail_source_pixels = (UINT64_C(16) << 20) / sizeof(uint32_t);
static const uint32_t load_dimension_limit = 0x7fffffffu;

static iw_string load_string(dd_string s)
{
	return iw_string_make(s.p, s.len);
}

static void load_log(iw_log_level level, iw_string first, iw_string second, iw_string third)
{
	uint8_t text[1024];
	iw_string_buf out = iw_string_buf_make(iw_slice_u8_make(text, sizeof text));
	iw_string_buf_add(&out, first);
	iw_string_buf_add(&out, second);
	iw_string_buf_add(&out, third);
	iw_log_write(level, iw_string_buf_text(&out));
}

static void load_set_info(iw_info_text* info, iw_string text)
{
	const size_t n = text.len < sizeof info->text - 1 ? text.len : sizeof info->text - 1;
	if (n != 0) memcpy(info->text, text.p, n);
	info->text[n] = 0;
	info->len = n;
}

/* The size a picture is decoded to: its own, or the largest that fits edge by edge once it is larger (FitThumbnail). */
static SIZE load_fit_thumbnail(uint32_t width, uint32_t height, int32_t edge)
{
	SIZE size;
	size.cx = (LONG)width;
	size.cy = (LONG)height;
	if (edge > 0 && (size.cx > edge || size.cy > edge))
	{
		SIZE box;
		box.cx = edge;
		box.cy = edge;
		return iw_fit_to_box(size, box);
	}
	return size;
}

static bool load_finish_thumbnail(iw_dib* dib, iw_dib* source, const iw_status* status, SIZE fit)
{
	if (iw_status_stale(status)) return false;
	const SIZE pixels = iw_dib_size(source);
	if (fit.cx != pixels.cx || fit.cy != pixels.cy)
	{
		return iw_dib_scale_to(source, fit, status, dib);
	}
	iw_dib_attach(dib, source);
	return true;
}

static bool load_orient(iw_dib* dib, dd_orientation orientation, const iw_status* status)
{
	const lf_picture_turn turn = lf_turn_from_orientation(orientation);
	if (turn.clockwise_degrees == 0 && !turn.mirrored) return true;
	const uint32_t w = iw_dib_width(dib);
	const uint32_t h = iw_dib_height(dib);
	const uint32_t bpp = iw_dib_bpp(dib);
	const size_t bytes = bpp / 8;
	const bool swap = dd_orientation_swaps_axes(orientation);
	iw_dib upright = {0};
	if (bytes == 0 || !iw_dib_create(&upright, swap ? h : w, swap ? w : h, bpp, false)) return false;
	if (bpp == 8) memcpy(iw_dib_palette(&upright), iw_dib_palette(dib), 256 * sizeof(RGBQUAD));
	for (uint32_t y = 0; y < h; ++y)
	{
		if (iw_status_stale(status))
		{
			iw_dib_close(&upright);
			return false;
		}
		const uint8_t* row = iw_dib_row(dib, y);
		for (uint32_t x = 0; x < w; ++x)
		{
			const uint32_t mirrored_x = turn.mirrored ? w - 1 - x : x;
			uint32_t dx = mirrored_x, dy = y;
			switch (turn.clockwise_degrees)
			{
			case 90:
				dx = h - 1 - y;
				dy = mirrored_x;
				break;
			case 180:
				dx = w - 1 - mirrored_x;
				dy = h - 1 - y;
				break;
			case 270:
				dx = y;
				dy = w - 1 - mirrored_x;
				break;
			}
			memcpy(iw_dib_pixel(&upright, dx, dy), row + (size_t)x * bytes, bytes);
		}
	}
	const SIZE original = iw_dib_original_size(dib);
	upright.size_original = swap ? (SIZE){original.cy, original.cx} : original;
	upright.info_text = dib->info_text;
	upright.jpeg_scale = dib->jpeg_scale;
	iw_dib_attach(dib, &upright);
	return true;
}

/* A file opened for reading. Its handle is closed by load_file_close, once, after the decode that reads it. */
typedef struct load_file
{
	HANDLE handle;
	uint64_t length;
} load_file;

static void load_file_open(load_file* file, const wchar_t* path)
{
	LARGE_INTEGER size;
	file->handle = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
	                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	file->length = 0;
	size.QuadPart = 0;
	if (file->handle != INVALID_HANDLE_VALUE && GetFileType(file->handle) == FILE_TYPE_DISK &&
	    GetFileSizeEx(file->handle, &size) && size.QuadPart >= 0)
		file->length = (uint64_t)size.QuadPart;
}

static void load_file_close(load_file* file)
{
	if (file->handle != INVALID_HANDLE_VALUE) CloseHandle(file->handle);
	file->handle = INVALID_HANDLE_VALUE;
}

static uint64_t load_file_size(void* ctx)
{
	return ((const load_file*)ctx)->length;
}

/* Up to dst.len bytes from offset, fewer only at the end of the file (dd_file_reader's contract). */
static dd_status load_file_read(void* ctx, uint64_t offset, dd_slice_u8 dst, size_t* got)
{
	const load_file* file = ctx;
	LARGE_INTEGER where;
	DWORD read = 0;
	size_t count;
	*got = 0;
	if (offset >= file->length || dst.len == 0) return DD_OK;
	count = dst.len;
	if (count > file->length - offset) count = (size_t)(file->length - offset);
	if (count > MAXDWORD) count = MAXDWORD;
	where.QuadPart = (LONGLONG)offset;
	if (!SetFilePointerEx(file->handle, where, NULL, FILE_BEGIN)) return DD_IO;
	if (!ReadFile(file->handle, dst.p, (DWORD)count, &read, NULL)) return DD_IO;
	*got = read;
	return DD_OK;
}

static dd_file_reader load_file_stream(load_file* file)
{
	const dd_file_reader reader = {.size = load_file_size, .read_at = load_file_read, .ctx = file};
	return reader;
}

/* A picture held in memory, which is read but never written. */
typedef struct load_memory
{
	iw_view_u8 bytes;
} load_memory;

static uint64_t load_memory_size(void* ctx)
{
	return ((const load_memory*)ctx)->bytes.len;
}

static dd_status load_memory_read(void* ctx, uint64_t offset, dd_slice_u8 dst, size_t* got)
{
	const load_memory* memory = ctx;
	size_t count;
	*got = 0;
	if (offset >= memory->bytes.len || dst.len == 0) return DD_OK;
	count = memory->bytes.len - (size_t)offset;
	if (count > dst.len) count = dst.len;
	memcpy(dst.p, memory->bytes.p + (size_t)offset, count);
	*got = count;
	return DD_OK;
}

static dd_file_reader load_memory_stream(load_memory* memory)
{
	const dd_file_reader reader = {.size = load_memory_size, .read_at = load_memory_read, .ctx = memory};
	return reader;
}

static void swap_row_bytes(uint8_t* a, uint8_t* b, size_t count)
{
	uint8_t chunk[256];
	while (count != 0)
	{
		const size_t take = count < sizeof chunk ? count : sizeof chunk;
		memcpy(chunk, a, take);
		memcpy(a, b, take);
		memcpy(b, chunk, take);
		a += take;
		b += take;
		count -= take;
	}
}

/* Turns rows that were decoded top-down into a bottom-up DIB, in place. */
static void load_flip_to_bottom_up(iw_dib* dib)
{
	const uint32_t height = iw_dib_height(dib);
	const size_t stride = (size_t)dib->storage_width;
	for (uint32_t y = 0; y < height / 2; ++y)
		swap_row_bytes(iw_dib_row(dib, y), iw_dib_row(dib, height - 1 - y), stride);
}

/* The head of a file: the signature that names its format, then the PCX heuristic, then the extension. */
static bool load_identify(const dd_file_reader* input, iw_string extension, lf_image_format* format)
{
	uint8_t head[128];
	const uint64_t size = input->size(input->ctx);
	const size_t want = size < sizeof head ? (size_t)size : sizeof head;
	const dd_slice_u8 slice = {head, want};
	if (dd_file_read_exact(input, 0, slice) != DD_OK) return false;

	const dd_view_u8 view = {head, want};
	*format = lf_file_type_info_of(lf_identify(view))->image;
	if (*format != LF_IMAGE_FORMAT_UNKNOWN) return true;
	/* PCX has no strong signature. The full header and pixels are still validated by libfiles. */
	if (want == sizeof head && head[0] == 0x0a && head[1] <= 5 && head[2] == 1 && head[3] == 8)
	{
		*format = LF_IMAGE_FORMAT_PCX;
		return true;
	}
	*format = lf_file_type_info_of(lf_file_type_from_extension(dd_string_make(extension.p, extension.len)))->image;
	return true;
}

typedef struct load_mip_sum
{
	uint64_t b, g, r, a;
} load_mip_sum;

typedef struct load_native_state
{
	lf_image_format format;
	dd_orientation orientation;
	const iw_status* status;
	int32_t edge;
	iw_arena* arena;
	iw_dib dib;               /* the frame, as the sink builds it */
	lf_document_frame source; /* the frame the decoder announced */
	uint32_t* row;            /* one row of BGRA pixels, when a row is converted through one */
	size_t row_len;           /* the row's length; 0 when there is none */
	size_t packed;            /* the palette entries of the storage; 0 when it has no palette */
	uint32_t mip_step;
	load_mip_sum* mip_sums;
	bool complete;
	bool stopped_after_first;
	bool failed;
	char failure[256]; /* why the decode stopped, as the log shows it */
} load_native_state;

static void native_fail(load_native_state* state, const char* message)
{
	if (state->failed) return;
	state->failed = true;
	iw_string_buf text = iw_string_buf_make(iw_slice_u8_make((uint8_t*)state->failure, sizeof state->failure));
	iw_string_buf_add(&text, iw_string_cstr(message));
}

/* Fuse the 2x box passes for large rasters. Keep the last level that still covers the target. */
static SIZE native_mip_size(load_native_state* state, const lf_document_frame* frame)
{
	SIZE size = {(LONG)frame->width, (LONG)frame->height};
	if (state->edge <= 0 || (uint64_t)frame->width * frame->height <= load_thumbnail_source_pixels) return size;
	const SIZE fit = load_fit_thumbnail(frame->width, frame->height, state->edge);
	uint32_t step = 1;
	while (size.cx != 1 || size.cy != 1)
	{
		const SIZE half = {(size.cx - 1) / 2 + 1, (size.cy - 1) / 2 + 1};
		if (half.cx < fit.cx || half.cy < fit.cy) break;
		size = half;
		step *= 2;
	}
	if (step > 1) state->mip_step = step;
	return size;
}

static bool native_begin_frame(void* ctx, const lf_document_frame* frame)
{
	load_native_state* state = ctx;
	if (state->complete)
	{
		state->stopped_after_first = true;
		return false;
	}
	const SIZE size = native_mip_size(state, frame);
	state->packed = lf_palette_entries(frame->storage);
	uint32_t bits = 32;
	if (state->mip_step == 0)
	{
		if (state->packed != 0)
		{
			const bool eight = state->format == LF_IMAGE_FORMAT_BMP || state->format == LF_IMAGE_FORMAT_GIF ||
			                   state->format == LF_IMAGE_FORMAT_PCX || frame->storage == LF_DOCUMENT_STORAGE_INDEXED2;
			bits = eight ? 8 : lf_storage_bits(frame->storage);
		}
		else if (frame->storage == LF_DOCUMENT_STORAGE_GRAY8)
		{
			bits = 8;
		}
		else if ((frame->storage == LF_DOCUMENT_STORAGE_BGR24 && state->format != LF_IMAGE_FORMAT_TIFF) ||
		         (state->format == LF_IMAGE_FORMAT_BMP &&
		          (frame->storage == LF_DOCUMENT_STORAGE_BGRX32 || frame->storage == LF_DOCUMENT_STORAGE_BGRA32)))
		{
			bits = 24;
		}
	}

	if (state->mip_step != 0)
	{
		const uint64_t count = (uint64_t)size.cx * (uint64_t)size.cy;
		const uint64_t block_width = frame->width < state->mip_step ? frame->width : state->mip_step;
		const uint64_t block_height = frame->height < state->mip_step ? frame->height : state->mip_step;
		if (count > ((UINT64_C(16) << 20) / sizeof(load_mip_sum)) || block_width * block_height > UINT64_MAX / 65536)
		{
			native_fail(state, "Thumbnail reduction exceeds decode limits");
			return false;
		}
		state->mip_sums = iw_arena_array(state->arena, (size_t)count, sizeof(*state->mip_sums), _Alignof(load_mip_sum));
		if (state->mip_sums == NULL)
		{
			native_fail(state, "Not enough memory to reduce the thumbnail");
			return false;
		}
		memset(state->mip_sums, 0, (size_t)count * sizeof(*state->mip_sums));
	}
	if (!iw_dib_create(&state->dib, (uint32_t)size.cx, (uint32_t)size.cy, bits, false)) return false;
	state->source = *frame;
	if (state->mip_step != 0 || (state->packed == 0 && bits != lf_storage_bits(frame->storage)))
	{
		if (frame->width > load_pixel_limit) return false;
		state->row = iw_arena_array(state->arena, frame->width, sizeof(uint32_t), _Alignof(uint32_t));
		if (state->row == NULL)
		{
			native_fail(state, "bad allocation");
			return false;
		}
		state->row_len = frame->width;
	}
	if (state->packed != 0 && state->mip_step == 0)
	{
		const size_t count = state->packed < frame->palette.len ? state->packed : frame->palette.len;
		if (count == 0) return false;
		RGBQUAD* palette = iw_dib_palette(&state->dib);
		memcpy(palette, frame->palette.p, count * sizeof(RGBQUAD));
		if (frame->has_transparent && frame->transparent < count) palette[frame->transparent].rgbReserved = 0;
	}
	return true;
}

static void native_mip_row(load_native_state* state, uint32_t y, dd_view_u32 pixels)
{
	const uint32_t width = iw_dib_width(&state->dib);
	load_mip_sum* sums = state->mip_sums + (size_t)(y / state->mip_step) * width;
	for (uint32_t x = 0, start = 0; x < width; ++x)
	{
		const size_t remaining = pixels.len - start;
		const uint32_t end = start + (remaining < state->mip_step ? (uint32_t)remaining : state->mip_step);
		load_mip_sum sum = sums[x];
		for (; start < end; ++start)
		{
			const uint32_t bgra = pixels.p[start];
			const uint32_t a = bgra >> 24;
			sum.b += (bgra & 255) * a;
			sum.g += ((bgra >> 8) & 255) * a;
			sum.r += ((bgra >> 16) & 255) * a;
			sum.a += a;
		}
		sums[x] = sum;
	}
}

static void native_row(void* ctx, uint32_t y, dd_view_u8 bytes)
{
	load_native_state* state = ctx;
	if (state->failed || !iw_dib_is_open(&state->dib)) return;
	if (y >= state->source.height)
	{
		native_fail(state, "Decoded image row out of range");
		return;
	}
	uint8_t* dst = iw_dib_row(&state->dib, y / (state->mip_step != 0 ? state->mip_step : 1));
	const uint32_t source_bits = lf_storage_bits(state->source.storage);
	const uint32_t bpp = iw_dib_bpp(&state->dib);
	const uint32_t width = iw_dib_width(&state->dib);
	const size_t storage = (size_t)state->dib.storage_width;

	if (state->mip_step == 0 && state->packed != 0 && bpp == 8 && source_bits < 8)
	{
		const size_t needed = ((size_t)state->source.width * source_bits + 7) / 8;
		if (bytes.len < needed)
		{
			native_fail(state, "Short decoded image row");
			return;
		}
		const uint32_t mask = (UINT32_C(1) << source_bits) - 1;
		for (uint32_t x = 0; x < state->source.width; ++x)
		{
			const size_t bit = (size_t)x * source_bits;
			const uint32_t shift = 8 - source_bits - (uint32_t)(bit % 8);
			dst[x] = (uint8_t)((bytes.p[bit / 8] >> shift) & mask);
		}
		memset(dst + state->source.width, 0, storage - state->source.width);
		return;
	}
	if (state->mip_step == 0 && bpp == source_bits && state->source.storage != LF_DOCUMENT_STORAGE_BGRX32)
	{
		if (bytes.len < storage)
		{
			native_fail(state, "Short decoded image row");
			return;
		}
		memcpy(dst, bytes.p, storage);
		return;
	}

	const size_t row_bytes = lf_document_row_bytes(state->source.width, state->source.storage);
	if (bytes.len < row_bytes)
	{
		native_fail(state, "Short decoded image row");
		return;
	}
	const lf_pixel_rows pixels = {
		.width = state->source.width,
		.height = 1,
		.storage = state->source.storage,
		.stride = row_bytes,
		.bottom_up = false,
		.pixels = {bytes.p, row_bytes},
		.palette = state->source.palette,
		.has_transparent = state->source.has_transparent,
		.transparent = state->source.transparent,
	};
	dd_error error;
	memset(&error, 0, sizeof error);
	if (state->row_len == 0)
	{
		const dd_slice_u32 out = {(uint32_t*)dst, width};
		if (lf_copy_bgra(&pixels, out, width, false, &error) != DD_OK) native_fail(state, error.text);
		return;
	}

	const dd_slice_u32 converted = {state->row, state->row_len};
	if (lf_copy_bgra(&pixels, converted, state->source.width, false, &error) != DD_OK)
	{
		native_fail(state, error.text);
		return;
	}
	if (state->mip_step != 0)
	{
		native_mip_row(state, y, (dd_view_u32){state->row, state->row_len});
		return;
	}
	if (bpp == 32)
	{
		memcpy(dst, state->row, (size_t)width * sizeof(*state->row));
		return;
	}
	for (uint32_t x = 0; x < width; ++x)
	{
		const uint32_t pixel = state->row[x];
		dst[x * 3] = (uint8_t)pixel;
		dst[x * 3 + 1] = (uint8_t)(pixel >> 8);
		dst[x * 3 + 2] = (uint8_t)(pixel >> 16);
	}
	memset(dst + (size_t)width * 3, 0, storage - (size_t)width * 3);
}

static void native_end_frame(void* ctx, const lf_document_frame* frame)
{
	load_native_state* state = ctx;
	const uint32_t step = state->mip_step;
	if (step != 0)
	{
		const uint32_t width = iw_dib_width(&state->dib);
		const uint32_t height = iw_dib_height(&state->dib);
		for (uint32_t y = 0; y < height; ++y)
		{
			if (iw_status_stale(state->status)) return;
			uint8_t* row = iw_dib_row(&state->dib, y);
			const uint32_t rows = frame->height - y * step;
			for (uint32_t x = 0; x < width; ++x)
			{
				const uint32_t columns = frame->width - x * step;
				const uint64_t count = (uint64_t)(rows < step ? rows : step) * (columns < step ? columns : step);
				const load_mip_sum sum = state->mip_sums[(size_t)y * width + x];
				const uint64_t a = (sum.a + count / 2) / count;
				if (a != 0)
				{
					row[x * 4] = (uint8_t)((sum.b + sum.a / 2) / sum.a);
					row[x * 4 + 1] = (uint8_t)((sum.g + sum.a / 2) / sum.a);
					row[x * 4 + 2] = (uint8_t)((sum.r + sum.a / 2) / sum.a);
				}
				row[x * 4 + 3] = (uint8_t)a;
			}
		}
	}
	state->complete = true;
}

static bool native_cancelled(void* ctx)
{
	const load_native_state* state = ctx;
	return state->failed || iw_status_stale(state->status);
}

static void native_progress(void* ctx, uint32_t current, uint32_t total)
{
	const load_native_state* state = ctx;
	(void)iw_status_report(state->status, (int32_t)current, (int32_t)total);
}

static void native_warning(void* ctx, dd_string text)
{
	(void)ctx;
	load_log(IW_LOG_WARN, IW_STR("Image decode: "), load_string(text), IW_STR(""));
}

static void native_metadata(void* ctx, lf_document_metadata kind, dd_view_u8 bytes)
{
	load_native_state* state = ctx;
	if (state->format != LF_IMAGE_FORMAT_JPEG || kind != LF_DOCUMENT_METADATA_EXIF) return;
	if (bytes.len >= 6 && memcmp(bytes.p, "Exif\0\0", 6) == 0)
	{
		bytes.p += 6;
		bytes.len -= 6;
	}
	const lf_exif_summary exif = lf_summarize_exif(bytes);
	state->orientation = dd_orientation_from_u32(exif.has_orientation ? exif.orientation : 0);
}

/* What a native decode produced, attached to the caller's DIB when it is usable (ReadNative after the decode). */
static bool load_native_result(iw_dib* dib, load_native_state* state, dd_status code,
                               const lf_document_outcome* outcome, const dd_error* error)
{
	if (code == DD_CANCELLED || iw_status_stale(state->status)) return false;

	const iw_string error_text = iw_string_cstr(error->text);
	const bool keep_first = state->stopped_after_first ||
	                        (code == DD_TRUNCATED &&
	                         (state->format == LF_IMAGE_FORMAT_GIF || state->format == LF_IMAGE_FORMAT_TIFF));
	if (!state->complete || (code != DD_OK && !keep_first))
	{
		load_log(IW_LOG_WARN, IW_STR("Image decode: "),
		         error_text.len != 0 ? error_text : IW_STR("no complete picture within limits"), IW_STR(""));
		return false;
	}
	if (error_text.len != 0)
		load_log(IW_LOG_WARN, IW_STR("Image decode: "), error_text, IW_STR("; showing the first frame"));

	const uint32_t width = outcome->info.width != 0 ? outcome->info.width : iw_dib_width(&state->dib);
	const uint32_t height = outcome->info.height != 0 ? outcome->info.height : iw_dib_height(&state->dib);
	if (width > load_dimension_limit || height > load_dimension_limit) return false;
	state->dib.size_original.cx = (LONG)width;
	state->dib.size_original.cy = (LONG)height;
	if (state->format == LF_IMAGE_FORMAT_JPEG && state->edge == 0) state->dib.jpeg_scale = 1;

	const lf_file_type_info_list types = lf_file_types();
	for (size_t i = 0; i < types.len; ++i)
	{
		if (types.p[i].image == state->format)
		{
			load_set_info(&state->dib.info_text, load_string(types.p[i].name));
			break;
		}
	}
	const SIZE fit = load_fit_thumbnail(state->source.width, state->source.height, state->edge);
	iw_dib filtered = {0};
	const bool ok = load_finish_thumbnail(&filtered, &state->dib, state->status, fit) &&
	                load_orient(&filtered, state->orientation, state->status);
	if (ok) iw_dib_attach(dib, &filtered);
	iw_dib_close(&filtered);
	return ok;
}

/* The libfiles document path (ReadNative): the first frame at full size or fitted to the thumbnail box. */
static bool load_native(iw_dib* dib, const dd_file_reader* input, lf_image_format format, const iw_status* status,
                        int32_t edge, iw_arena* arena, iw_string failure)
{
	load_native_state state;
	memset(&state, 0, sizeof state);
	state.format = format;
	state.status = status;
	state.edge = edge;
	state.arena = arena;
	const lf_document_sink sink = {
		.ctx = &state,
		.begin_frame = native_begin_frame,
		.row = native_row,
		.end_frame = native_end_frame,
		.metadata = native_metadata,
		.cancelled = native_cancelled,
		.progress = native_progress,
		.warning = native_warning,
	};
	lf_document_options options = lf_document_options_default();
	options.maximum_working_bytes = load_working_limit;
	options.thumbnail_width = edge > 0 ? (uint32_t)edge : 0;
	options.thumbnail_height = options.thumbnail_width;
	options.legacy_tiff_storage = true;

	lf_document_outcome outcome;
	memset(&outcome, 0, sizeof outcome);
	dd_error error;
	memset(&error, 0, sizeof error);
	const dd_status code = lf_decode_document(input, format, &options, iw_dd_allocator(), NULL, &sink, &outcome, &error);
	bool ok = false;
	if (state.failed)
	{
		load_log(IW_LOG_WARN, failure, iw_string_cstr(state.failure), IW_STR(""));
	}
	else
	{
		ok = load_native_result(dib, &state, code, &outcome, &error);
	}
	iw_dib_close(&state.dib);
	return ok;
}

typedef struct load_packed_state
{
	iw_dib dib;
	const iw_status* status;
	int32_t edge;
	bool jpeg;
	bool skipped;
} load_packed_state;

static dd_image_slice load_packed_allocate(void* ctx, const lf_frame_info* frame)
{
	load_packed_state* state = ctx;
	dd_image_slice buffer = {0};
	if (state->jpeg)
	{
		const uint32_t edge = (uint32_t)state->edge;
		const bool shrinking_thumbnail = edge != 0 && (frame->source_width > edge || frame->source_height > edge);
		/* libfiles calls allocate, not accept, before starting JPEG decompression. */
		state->skipped = frame->working_bytes > load_working_limit ||
		                 (frame->scale_denominator == 1 && !shrinking_thumbnail);
		if (state->skipped) return buffer;
	}
	if (frame->source_width > load_dimension_limit || frame->source_height > load_dimension_limit ||
	    (uint64_t)frame->width * frame->height > load_pixel_limit ||
	    !iw_dib_create(&state->dib, frame->width, frame->height, 32, false))
		return buffer;
	buffer.pixels = state->dib.bits;
	buffer.stride = (ptrdiff_t)state->dib.storage_width;
	buffer.width = (int32_t)frame->width;
	buffer.height = (int32_t)frame->height;
	buffer.format = frame->format;
	return buffer;
}

static bool load_packed_cancelled(void* ctx)
{
	const load_packed_state* state = ctx;
	return iw_status_stale(state->status);
}

/* WebP or a JPEG preview/thumbnail. The legacy document decoder still handles full-size JPEG viewing. */
static bool load_packed(iw_dib* dib, const dd_file_reader* input, const iw_status* status, SIZE target, bool jpeg,
                        int32_t edge, bool fit_box)
{
	load_packed_state state = {.status = status, .edge = edge, .jpeg = jpeg};
	const lf_image_sink sink = {
		.ctx = &state,
		.allocate = load_packed_allocate,
		.cancelled = load_packed_cancelled,
	};
	lf_decode_options options = lf_decode_options_default();
	options.source_format = jpeg ? LF_IMAGE_FORMAT_JPEG : LF_IMAGE_FORMAT_WEBP;
	if (jpeg && target.cx != target.cy)
	{
		lf_frame_info info = {0};
		dd_error header_error = {0};
		if (lf_decode_info(input, &options, iw_dd_allocator(), NULL, &info, &header_error) != DD_OK)
		{
			if (!iw_status_stale(status))
				load_log(IW_LOG_WARN, IW_STR("JPEG preview header: "),
				         header_error.text[0] != 0 ? iw_string_cstr(header_error.text)
				                                   : IW_STR("image dimensions unavailable"),
				         IW_STR("; trying the full decoder"));
			return false;
		}
		if (dd_orientation_swaps_axes(info.orientation)) target = (SIZE){target.cy, target.cx};
	}
	options.target_width = target.cx > 0 ? (uint32_t)target.cx : 0;
	options.target_height = target.cy > 0 ? (uint32_t)target.cy : 0;
	options.fit_within_target = fit_box;

	lf_decode_outcome outcome;
	memset(&outcome, 0, sizeof outcome);
	dd_error error;
	memset(&error, 0, sizeof error);
	const dd_status code = lf_decode(input, &options, iw_dd_allocator(), NULL, &sink, &outcome, &error);
	bool ok = false;
	if (!state.skipped && !iw_status_stale(status))
	{
		if (code != DD_OK || !iw_dib_is_open(&state.dib))
		{
			load_log(IW_LOG_WARN, jpeg ? IW_STR("JPEG preview decode: ") : IW_STR("WebP decode: "),
			         error.text[0] != 0 ? iw_string_cstr(error.text) : IW_STR("image exceeds decode limits"),
			         IW_STR(""));
		}
		else
		{
			load_flip_to_bottom_up(&state.dib);
			if (jpeg && outcome.frame.format == DD_PIXEL_BGRX8)
			{
				for (uint32_t y = 0; y < outcome.frame.height; ++y)
				{
					uint8_t* row = iw_dib_row(&state.dib, y);
					for (uint32_t x = 0; x < outcome.frame.width; ++x) row[(size_t)x * 4 + 3] = 255;
				}
			}
			state.dib.size_original.cx = (LONG)outcome.frame.source_width;
			state.dib.size_original.cy = (LONG)outcome.frame.source_height;
			if (jpeg) state.dib.jpeg_scale = outcome.frame.scale_denominator;
			load_set_info(&state.dib.info_text, jpeg ? IW_STR("JPEG") : IW_STR("WebP"));
			const SIZE fit = edge > 0
			                     ? load_fit_thumbnail(outcome.frame.source_width, outcome.frame.source_height, edge)
			                     : iw_dib_size(&state.dib);
			iw_dib filtered = {0};
			ok = load_finish_thumbnail(&filtered, &state.dib, status, fit) &&
			     load_orient(&filtered, outcome.frame.orientation, status);
			if (ok) iw_dib_attach(dib, &filtered);
			iw_dib_close(&filtered);
		}
	}
	iw_dib_close(&state.dib);
	return ok;
}

/* The Windows Imaging Component objects one decode holds, released together by load_wic_release. */
typedef struct load_wic_objects
{
	IWICImagingFactory* factory;
	IWICBitmapDecoder* decoder;
	IWICBitmapFrameDecode* frame;
	IWICFormatConverter* converter;
	IWICBitmapScaler* scaler;
} load_wic_objects;

static void load_wic_release(load_wic_objects* objects)
{
	if (objects->scaler != NULL) IWICBitmapScaler_Release(objects->scaler);
	if (objects->converter != NULL) IWICFormatConverter_Release(objects->converter);
	if (objects->frame != NULL) IWICBitmapFrameDecode_Release(objects->frame);
	if (objects->decoder != NULL) IWICBitmapDecoder_Release(objects->decoder);
	if (objects->factory != NULL) IWICImagingFactory_Release(objects->factory);
	memset(objects, 0, sizeof *objects);
}

/* Decodes the file's first frame at the thumbnail size into decoded, top-down (ReadWindowsCodec). */
static HRESULT load_wic_decode(load_wic_objects* objects, HANDLE file, const iw_status* status, int32_t edge,
                               iw_dib* decoded, SIZE* original)
{
	HRESULT hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory,
	                              (void**)&objects->factory);
	if (FAILED(hr)) return hr;

	LARGE_INTEGER zero;
	zero.QuadPart = 0;
	if (!SetFilePointerEx(file, zero, NULL, FILE_BEGIN))
	{
		const DWORD error = GetLastError();
		return HRESULT_FROM_WIN32(error);
	}
	hr = IWICImagingFactory_CreateDecoderFromFileHandle(objects->factory, (ULONG_PTR)file, NULL,
	                                                    WICDecodeMetadataCacheOnDemand, &objects->decoder);
	if (FAILED(hr)) return hr;
	hr = IWICBitmapDecoder_GetFrame(objects->decoder, 0, &objects->frame);
	if (FAILED(hr)) return hr;

	UINT width = 0;
	UINT height = 0;
	hr = IWICBitmapFrameDecode_GetSize(objects->frame, &width, &height);
	if (FAILED(hr)) return hr;
	if (width == 0 || height == 0 || (uint64_t)width * height > load_pixel_limit)
		return WINCODEC_ERR_IMAGESIZEOUTOFRANGE;
	const SIZE size = load_fit_thumbnail(width, height, edge);

	hr = IWICImagingFactory_CreateFormatConverter(objects->factory, &objects->converter);
	if (FAILED(hr)) return hr;
	hr = IWICFormatConverter_Initialize(objects->converter, (IWICBitmapSource*)objects->frame,
	                                    &GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, NULL, 0.0,
	                                    WICBitmapPaletteTypeCustom);
	if (FAILED(hr)) return hr;

	IWICBitmapSource* source = (IWICBitmapSource*)objects->converter;
	if ((UINT)size.cx != width || (UINT)size.cy != height)
	{
		hr = IWICImagingFactory_CreateBitmapScaler(objects->factory, &objects->scaler);
		if (FAILED(hr)) return hr;
		hr = IWICBitmapScaler_Initialize(objects->scaler, source, (UINT)size.cx, (UINT)size.cy,
		                                 WICBitmapInterpolationModeFant);
		if (FAILED(hr)) return hr;
		source = (IWICBitmapSource*)objects->scaler;
	}
	if (iw_status_stale(status)) return HRESULT_FROM_WIN32(ERROR_CANCELLED);

	if (!iw_dib_create(decoded, (uint32_t)size.cx, (uint32_t)size.cy, 32, false)) return E_OUTOFMEMORY;
	const UINT stride = (UINT)decoded->storage_width;
	hr = IWICBitmapSource_CopyPixels(source, NULL, stride, stride * (UINT)iw_dib_height(decoded), decoded->bits);
	if (FAILED(hr)) return hr;
	if (iw_status_stale(status)) return HRESULT_FROM_WIN32(ERROR_CANCELLED);

	original->cx = (LONG)width;
	original->cy = (LONG)height;
	return S_OK;
}

static HRESULT load_windows_codec_read(iw_dib* dib, HANDLE file, const iw_status* status, int32_t edge)
{
	load_wic_objects objects;
	iw_dib decoded;
	SIZE original;
	memset(&objects, 0, sizeof objects);
	memset(&decoded, 0, sizeof decoded);
	memset(&original, 0, sizeof original);
	const HRESULT hr = load_wic_decode(&objects, file, status, edge, &decoded, &original);
	load_wic_release(&objects);
	if (FAILED(hr))
	{
		iw_dib_close(&decoded);
		return hr;
	}
	load_flip_to_bottom_up(&decoded);
	decoded.size_original = original;
	load_set_info(&decoded.info_text, IW_STR("Windows image codec"));
	iw_dib_attach(dib, &decoded);
	return S_OK;
}

/* The Windows Imaging Component fallback, with its failures logged as ReadWindowsCodec's caller logs them. */
static bool load_windows_codec(iw_dib* dib, HANDLE file, const iw_status* status, int32_t edge)
{
	const HRESULT hr = load_windows_codec_read(dib, file, status, edge);
	if (FAILED(hr) && hr != WINCODEC_ERR_COMPONENTNOTFOUND && hr != WINCODEC_ERR_UNKNOWNIMAGEFORMAT &&
	    hr != HRESULT_FROM_WIN32(ERROR_CANCELLED))
	{
		char code[16];
		snprintf(code, sizeof code, "0x%08" PRIx32, (uint32_t)hr);
		load_log(IW_LOG_WARN, IW_STR("Windows image decode: HRESULT "), iw_string_cstr(code), IW_STR(""));
	}
	return SUCCEEDED(hr);
}

/* Identifies the input and decodes it with the first decoder that takes its format (Decode). file is the handle the
   input reads from, or INVALID_HANDLE_VALUE for bytes, which the Windows codec cannot take. */
static bool load_decode(iw_dib* dib, const dd_file_reader* input, iw_string extension, HANDLE file,
                        const iw_status* status, int32_t edge, SIZE target, bool fit_box, iw_arena* arena,
                        iw_string failure)
{
	if (input->size(input->ctx) == 0 || iw_status_stale(status)) return false;
	lf_image_format format = LF_IMAGE_FORMAT_UNKNOWN;
	if (!load_identify(input, extension, &format))
	{
		load_log(IW_LOG_WARN, failure, IW_STR("the file could not be read"), IW_STR(""));
		return false;
	}
	if (format == LF_IMAGE_FORMAT_JPEG && (edge > 0 || (target.cx > 0 && target.cy > 0)))
	{
		const SIZE box = edge > 0 ? (SIZE){edge, edge} : target;
		if (load_packed(dib, input, status, box, true, edge, edge > 0 || fit_box)) return true;
		if (iw_status_stale(status)) return false;
	}
	if (lf_can_decode_document(format)) return load_native(dib, input, format, status, edge, arena, failure);
	if (format == LF_IMAGE_FORMAT_WEBP) return load_packed(dib, input, status, (SIZE){edge, edge}, false, edge, false);
	if (file == INVALID_HANDLE_VALUE) return false;
	return load_windows_codec(dib, file, status, edge);
}

static bool load_path_with(iw_dib* dib, iw_string path, const iw_status* status, int32_t edge, SIZE target,
                           bool fit_box, iw_arena* arena)
{
	const iw_wslice wide = iw_text_wide_arena(arena, path);
	if (wide.p == NULL)
	{
		iw_log_last_error(IW_STR("Convert image path to Unicode"));
		return false;
	}
	load_file file;
	load_file_open(&file, wide.p);
	if (file.handle == INVALID_HANDLE_VALUE)
	{
		iw_log_last_error(IW_STR("Open image for reading"));
		return false;
	}

	const dd_file_reader input = load_file_stream(&file);
	const wchar_t* dot = PathFindExtensionW(wide.p);
	iw_string extension = iw_text_utf8_arena(arena, dot, wcslen(dot));
	if (extension.p == NULL) extension = IW_STR("");
	const bool ok = load_decode(dib, &input, extension, file.handle, status, edge, target, fit_box, arena,
	                            IW_STR("File image decode: "));
	load_file_close(&file);
	return ok;
}

static bool load_path(iw_dib* dib, iw_string path, const iw_status* status, bool thumbnail, int32_t edge, SIZE target,
                      bool fit_box)
{
	if (dib == NULL || path.len == 0 || (thumbnail && edge <= 0))
	{
		iw_log_write(IW_LOG_ERROR, IW_STR("Invalid image decode destination, path or thumbnail size"));
		return false;
	}
	iw_dib_close(dib);
	if (iw_status_stale(status)) return false;

	iw_arena arena;
	iw_arena_init_growable(&arena, 0);
	const bool ok = load_path_with(dib, path, status, thumbnail ? edge : 0, target, fit_box, &arena);
	iw_arena_free(&arena);
	return ok;
}

bool iw_load_path(iw_dib* dib, iw_string path, const iw_status* status, bool thumbnail, int32_t edge)
{
	return load_path(dib, path, status, thumbnail, edge, (SIZE){0, 0}, false);
}

bool iw_load_preview(iw_dib* dib, iw_string path, const iw_status* status, SIZE target, bool fit_box)
{
	return load_path(dib, path, status, false, 0, target, fit_box);
}

bool iw_load_bytes(iw_dib* dib, iw_view_u8 bytes, const iw_status* status, bool thumbnail)
{
	if (dib == NULL || (bytes.p == NULL && bytes.len != 0))
	{
		iw_log_write(IW_LOG_ERROR, IW_STR("Invalid image decode destination or buffer"));
		return false;
	}
	iw_dib_close(dib);

	load_memory memory;
	memory.bytes = bytes;
	const dd_file_reader input = load_memory_stream(&memory);
	iw_arena arena;
	iw_arena_init_growable(&arena, 0);
	const bool ok = load_decode(dib, &input, IW_STR(""), INVALID_HANDLE_VALUE, status, thumbnail ? IW_IMAGE_EDGE : 0,
	                            (SIZE){0, 0}, false, &arena, IW_STR("Memory image decode: "));
	iw_arena_free(&arena);
	return ok;
}

bool iw_load_resource(iw_dib* dib, uint32_t resource_id, const iw_status* status, bool thumbnail)
{
	const HMODULE instance = GetModuleHandleW(NULL);
	const HRSRC found = FindResourceW(instance, MAKEINTRESOURCEW(resource_id), L"image");
	const HGLOBAL loaded = found != NULL ? LoadResource(instance, found) : NULL;
	const DWORD size = found != NULL ? SizeofResource(instance, found) : 0;
	const uint8_t* bytes = loaded != NULL ? (const uint8_t*)LockResource(loaded) : NULL;
	if (bytes == NULL || size == 0)
	{
		char text[64];
		snprintf(text, sizeof text, "Image resource %" PRIu32 " could not be loaded", resource_id);
		iw_log_write(IW_LOG_ERROR, iw_string_cstr(text));
		return false;
	}
	const iw_view_u8 view = {bytes, size};
	return iw_load_bytes(dib, view, status, thumbnail);
}
