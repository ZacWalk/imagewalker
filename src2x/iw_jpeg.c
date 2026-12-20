/* ImageWalker 2.0, 2.2 and 2.3 in C: lossless JPEG transforms (iw_codec.h's JPEG section).

   A transform is libfiles' coefficient transform (lf_jpeg_transformer_transform): no pixel is decoded or recompressed, and
   every marker is kept. The partial-blocks policy is the legacy's: an edge block that is partial is kept, as transupp keeps
   it, and trimming happens only when it is asked for. The turn of an EXIF orientation is the legacy's
   jtransform_compose_exif_orientation(JXFORM_NONE, orientation): 2 flips left and right, 3 turns half a turn, 4 flips top
   and bottom, 5 transposes, 6 turns a quarter clockwise, 7 transverses and 8 turns a quarter counter-clockwise. A density
   is written in centimetres, as the legacy writes it: (pels + 50) / 100, at least 1. */

#include "iw_codec.h"

#include "libfiles/encode.h"

#include <string.h>

static iw_status iw_jpeg_status(dd_status status)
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
	case DD_INVALID_ARGUMENT:
	case DD_TOO_SMALL:
	case DD_NOT_FOUND:
	case DD_EXISTS:
	case DD_ACCESS_DENIED:
	case DD_IS_DIRECTORY:
	case DD_NOT_DIRECTORY:
	case DD_NOT_EMPTY:
	case DD_CHANGED:
	case DD_IO:
	case DD_TIMEOUT: return IW_FAILED;
	}
	return IW_FAILED;
}

static iw_status iw_jpeg_message(iw_error* error, iw_status status, const char* text)
{
	iw_error_set(error, status, text);
	return status;
}

/* The density in centimetres the legacy writes for pels pixels per metre: rounded, and at least 1 and at most 65535. */
static uint16_t iw_jpeg_density_cm(int32_t pels)
{
	const int64_t cm = ((int64_t)pels + 50) / 100;

	if (cm < 1) return 1;
	return cm > 65535 ? 65535 : (uint16_t)cm;
}

static bool iw_jpeg_progress_cb(void* context, uint64_t done, uint64_t total)
{
	const iw_progress* p = (const iw_progress*)context;
	if (iw_progress_cancelled(p)) return false;
	iw_progress_report(p, (uint32_t)done, (uint32_t)total);
	return !iw_progress_cancelled(p);
}

/* One coefficient transform of jpeg into arena: out is the turned JPEG's bytes there. Its failures are the legacy's words. */
static iw_status iw_jpeg_run(iw_view_u8 jpeg, lf_jpeg_transform transform, bool trim, bool grey, bool optimize,
                             bool progressive, const lf_jpeg_density* density, iw_arena* arena, iw_progress progress,
                             iw_view_u8* out, iw_error* error)
{
	lf_jpeg_transformer* transformer = NULL;
	lf_jpeg_encoder* encoder = NULL;
	lf_jpeg_transform_options options;
	lf_lossless_turn turn;
	dd_progress dd_prog;
	dd_arena out_arena;
	dd_memory_file mf;
	dd_file_writer writer;
	dd_view_u8 source;
	dd_view_u8 data;
	dd_error err;
	dd_status status;
	iw_status result;
	uint8_t* copy;

	*out = iw_view_u8_make(NULL, 0);
	source = dd_view_u8_make(jpeg.p, jpeg.len);
	status = lf_jpeg_transformer_create(iw_dd_allocator(), &transformer);
	if (status == DD_OK) status = lf_jpeg_encoder_create(iw_dd_allocator(), &encoder);
	if (status != DD_OK)
	{
		if (transformer != NULL) lf_jpeg_transformer_destroy(transformer, iw_dd_allocator());
		return iw_jpeg_message(error, iw_jpeg_status(status), "JPEG transformation could not start.");
	}

	dd_arena_init_growable(&out_arena, iw_dd_allocator(), 64 * 1024);
	dd_memory_file_growable(&mf, &out_arena);
	writer = dd_memory_file_writer(&mf);
	memset(&turn, 0, sizeof turn);
	memset(&err, 0, sizeof err);
	status = lf_jpeg_transformer_read_header(transformer, source, &err);
	if (status == DD_OK)
	{
		dd_prog.report = iw_jpeg_progress_cb;
		dd_prog.ctx = &progress;
		options = lf_jpeg_transform_options_default();
		options.transform = transform;
		options.policy = LF_JPEG_TRANSFORM_POLICY_PARTIAL_BLOCKS;
		options.trim = trim;
		options.force_grayscale = grey;
		options.optimize_coding = optimize;
		options.progressive = progressive;
		if (density != NULL)
		{
			options.has_density = true;
			options.density = *density;
		}
		options.progress = &dd_prog;
		status = lf_jpeg_transformer_transform(transformer, source, encoder, &options, &writer, &turn, &err);
	}

	result = IW_OK;
	if (turn.cancelled || status == DD_CANCELLED)
		result = iw_jpeg_message(error, IW_CANCELLED, "JPEG transformation was cancelled.");
	else if (turn.over_budget || turn.out_of_memory)
		result = iw_jpeg_message(error, IW_RESOURCE_LIMIT, "JPEG transformation exceeds the memory limit.");
	else if (turn.unsupported)
		result = iw_jpeg_message(error, IW_UNSUPPORTED, "Unsupported JPEG coefficient transform.");
	else if (turn.invalid)
		result = iw_jpeg_message(error, turn.truncated ? IW_TRUNCATED : IW_MALFORMED,
		                         err.text[0] != 0 ? err.text : "The JPEG could not be transformed.");
	else if (status != DD_OK)
		result = iw_jpeg_message(error, iw_jpeg_status(status), err.text[0] != 0 ? err.text : "The JPEG could not be transformed.");
	else
	{
		data = dd_memory_file_bytes(&mf);
		if (data.len == 0) result = iw_jpeg_message(error, IW_UNSUPPORTED, "Unsupported JPEG coefficient transform.");
		else
		{
			copy = iw_arena_alloc_uninit(arena, data.len, 1);
			if (copy == NULL)
				result = iw_jpeg_message(error, IW_RESOURCE_LIMIT, "JPEG transformation exceeds the memory limit.");
			else
			{
				memcpy(copy, data.p, data.len);
				*out = iw_view_u8_make(copy, data.len);
			}
		}
	}

	dd_arena_free(&out_arena);
	lf_jpeg_encoder_destroy(encoder, iw_dd_allocator());
	lf_jpeg_transformer_destroy(transformer, iw_dd_allocator());
	return result;
}

iw_status iw_jpeg_transform_bytes(iw_view_u8 jpeg, const iw_jpeg_options* options, iw_arena* arena,
                                  iw_progress progress, iw_view_u8* out, iw_error* error)
{
	lf_jpeg_transform transform;
	lf_jpeg_density density;
	bool plain;

	switch (options->turn)
	{
	case IW_JPEG_TURN_NONE: transform = LF_JPEG_TRANSFORM_NONE; break;
	case IW_JPEG_TURN_LEFT: transform = LF_JPEG_TRANSFORM_ROTATE270; break;
	case IW_JPEG_TURN_RIGHT: transform = LF_JPEG_TRANSFORM_ROTATE90; break;
	case IW_JPEG_TURN_180: transform = LF_JPEG_TRANSFORM_ROTATE180; break;
	case IW_JPEG_TURN_MIRROR_LR: transform = LF_JPEG_TRANSFORM_FLIP_HORIZONTAL; break;
	case IW_JPEG_TURN_MIRROR_TB: transform = LF_JPEG_TRANSFORM_FLIP_VERTICAL; break;
	case IW_JPEG_TURN_TRANSPOSE: transform = LF_JPEG_TRANSFORM_TRANSPOSE; break;
	case IW_JPEG_TURN_TRANSVERSE: transform = LF_JPEG_TRANSFORM_TRANSVERSE; break;
	default: return iw_jpeg_message(error, IW_UNSUPPORTED, "Unsupported JPEG coefficient transform.");
	}

	/* The tool copies a JPEG it is not asked to change; a save with a density always transforms it. An empty input goes to
	   libfiles, which names what is wrong with it. */
	plain = options->turn == IW_JPEG_TURN_NONE && !options->trim_edges && !options->grey_scale && !options->optimize &&
	        !options->progressive && !options->has_density && jpeg.len != 0;
	if (plain)
	{
		uint8_t* copy = iw_arena_alloc_uninit(arena, jpeg.len, 1);

		if (copy == NULL)
			return iw_jpeg_message(error, IW_RESOURCE_LIMIT, "JPEG transformation exceeds the memory limit.");
		memcpy(copy, jpeg.p, jpeg.len);
		*out = iw_view_u8_make(copy, jpeg.len);
		return IW_OK;
	}

	density.unit = LF_JPEG_DENSITY_UNIT_CENTIMETRES;
	density.x = options->density_x;
	density.y = options->density_y;
	return iw_jpeg_run(jpeg, transform, options->trim_edges, options->grey_scale, options->optimize,
	                   options->progressive, options->has_density ? &density : NULL, arena, progress, out, error);
}

iw_status iw_jpeg_orient_bytes(iw_view_u8 jpeg, uint32_t orientation, int32_t pels_x, int32_t pels_y, iw_arena* arena,
                               iw_view_u8* out, iw_progress progress, iw_error* error)
{
	static const lf_jpeg_transform turns[9] =
		{LF_JPEG_TRANSFORM_NONE,      LF_JPEG_TRANSFORM_NONE,          LF_JPEG_TRANSFORM_FLIP_HORIZONTAL,
	     LF_JPEG_TRANSFORM_ROTATE180, LF_JPEG_TRANSFORM_FLIP_VERTICAL, LF_JPEG_TRANSFORM_TRANSPOSE,
	     LF_JPEG_TRANSFORM_ROTATE90,  LF_JPEG_TRANSFORM_TRANSVERSE,    LF_JPEG_TRANSFORM_ROTATE270};
	lf_jpeg_density density;

	if (orientation < 2 || orientation > 8)
		return iw_jpeg_message(error, IW_UNSUPPORTED, "Unsupported JPEG coefficient transform.");
	density.unit = LF_JPEG_DENSITY_UNIT_CENTIMETRES;
	density.x = iw_jpeg_density_cm(pels_x);
	density.y = iw_jpeg_density_cm(pels_y);
	return iw_jpeg_run(jpeg, turns[orientation], false, false, false, false, &density, arena, progress, out, error);
}

iw_status iw_jpeg_transform(iw_view_u8 jpeg, const iw_jpeg_options* options, iw_progress progress, iw_file_temp* output,
                            iw_error* error)
{
	iw_arena arena;
	iw_view_u8 bytes;
	iw_status status;

	iw_arena_init_growable(&arena, (size_t)1 << 20);
	status = iw_jpeg_transform_bytes(jpeg, options, &arena, progress, &bytes, error);
	if (status == IW_OK && !iw_file_temp_write(output, bytes))
		status = iw_jpeg_message(error, IW_FAILED, "The transformed JPEG could not be written.");
	iw_arena_free(&arena);
	return status;
}
