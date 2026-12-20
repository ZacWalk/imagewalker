/* ImageWalker 2.0, 2.2 and 2.3 in C: Resize Images (ID_TOOLS_RESIZE), the batch tool that scales each picture to the size and the
   filter the tool holds (WP10).

   The options page is the fields of iw_dlg_resize.c. A picture's output size is the legacy's CFilterResize::ApplyFilter: the
   width and height, multiplied by the resolution when the unit is inches or centimetres; fitted to the picture's aspect
   ratio when Maintain aspect ratio is set (the smaller of the two fits, as MulDiv on 0x8000 decides); and held to the picture's
   own size when Only shrink is set. An animated picture is rendered first, as the legacy's ToolResize did: its frames are
   drawn on one canvas and kept as pages, and every page is scaled to the same size, so the saved picture keeps every frame.
   The picture is scaled by the filter's kernel (0 is the optimised path) and written with the same loader it was read with,
   under its own name, with the application's codec settings and the tool's resolution. */

#include "iw_app.h"
#include "iw_codec.h"
#include "iw_dlg.h"
#include "iw_file.h"
#include "iw_tool.h"

#include "resource.h"

#include <string.h>

static int32_t iw_resize_max(int32_t a, int32_t b)
{
	return a > b ? a : b;
}

static int32_t iw_resize_min(int32_t a, int32_t b)
{
	return a < b ? a : b;
}

/* ApplyFilter's sizes: the output width and height for a picture of image_width by image_height. */
static void iw_resize_output_size(const iw_resize_tool* t, int32_t image_width, int32_t image_height,
                                  int32_t* out_width, int32_t* out_height)
{
	int32_t cx = iw_resize_max(1, t->width);
	int32_t cy = iw_resize_max(1, t->height);

	if (t->type == 1)
	{
		cx *= iw_resize_max(1, iw_mul_div((int32_t)t->x_pels_per_meter, 100, 3937));
		cy *= iw_resize_max(1, iw_mul_div((int32_t)t->y_pels_per_meter, 100, 3937));
	}
	else if (t->type == 2)
	{
		cx *= iw_resize_max(1, iw_mul_div((int32_t)t->x_pels_per_meter, 100, 10000));
		cy *= iw_resize_max(1, iw_mul_div((int32_t)t->y_pels_per_meter, 100, 10000));
	}

	if (t->keep_aspect)
	{
		const int32_t sy = iw_mul_div(cy, 0x8000, image_height);
		const int32_t sx = iw_mul_div(cx, 0x8000, image_width);

		if (sy < sx) cx = iw_mul_div(cy, image_width, image_height);
		else cy = iw_mul_div(cx, image_height, image_width);
	}
	cx = iw_resize_max(1, cx);
	cy = iw_resize_max(1, cy);

	if (t->scale_down)
	{
		if (t->keep_aspect)
		{
			if (cx >= image_width && cy >= image_height)
			{
				cx = image_width;
				cy = image_height;
			}
		}
		else
		{
			cx = iw_resize_min(cx, image_width);
			cy = iw_resize_min(cy, image_height);
		}
	}

	*out_width = iw_resize_max(1, cx);
	*out_height = iw_resize_max(1, cy);
}

static HWND iw_resize_create_page(HWND parent, void* settings)
{
	return iw_dlg_resize_panel_create(parent, (iw_resize_tool*)settings);
}

static bool iw_resize_apply(HWND page, void* settings)
{
	(void)page;
	(void)settings;
	return true;
}

/* The bounds of a picture's pages: the union of their rectangles (the legacy's GetBoundingRect). */
static RECT iw_resize_bounds(const iw_image* image)
{
	RECT rc = {0, 0, 0, 0};

	for (uint32_t p = 0; p < image->page_count; ++p)
	{
		const iw_page* page = &image->pages[p];
		RECT r = {page->left, page->top, page->left + page->width, page->top + page->height};

		if (p == 0) rc = r;
		else UnionRect(&rc, &rc, &r);
	}
	return rc;
}

/* IW::Image::Render for an animated picture: one black canvas of the bounds, on which each frame is drawn at its own rectangle
   and copied to a new 32-bit page of the bounds. A frame with disposal method 2 clears the canvas once it is copied; the other
   methods change nothing, and a frame's delay is kept. */
static bool iw_resize_render(const iw_image* in, iw_image* out, iw_arena* scratch)
{
	const RECT bounds = iw_resize_bounds(in);
	const int32_t width = bounds.right - bounds.left;
	const int32_t height = bounds.bottom - bounds.top;
	iw_arena canvas_arena;
	iw_page canvas;
	uint32_t* row = NULL;
	bool ok = false;

	if (width <= 0 || height <= 0) return false;
	iw_arena_init_growable(&canvas_arena, 0);
	if (iw_page_alloc(&canvas_arena, IW_PF_32, 0, 0, width, height, &canvas) != IW_OK) goto done;
	row = (uint32_t*)iw_arena_array(&canvas_arena, (size_t)width, sizeof(uint32_t), _Alignof(uint32_t));
	if (row == NULL) goto done;

	for (uint32_t p = 0; p < in->page_count; ++p)
	{
		const iw_page* frame = &in->pages[p];
		const RECT destination = {frame->left, frame->top, frame->left + frame->width, frame->top + frame->height};
		const RECT source_rect = {0, 0, frame->width, frame->height};
		iw_page page;

		if (iw_render_to_page(&canvas, frame, destination, source_rect, scratch) != IW_OK) goto done;
		if (iw_page_alloc(&out->arena, IW_PF_32, bounds.left, bounds.top, width, height, &page) != IW_OK) goto done;
		for (int32_t y = 0; y < height; ++y)
		{
			iw_page_get_line(&canvas, y, 0, width, row);
			iw_page_set_line(&page, y, 0, width, row);
		}
		if (iw_page_disposal(frame) == 2) memset(canvas.bits, 0, canvas.bits_len);
		if ((frame->flags & IW_PAGE_HAS_TIME_DELAY) != 0)
		{
			page.time_delay_ms = frame->time_delay_ms;
			page.flags |= IW_PAGE_HAS_TIME_DELAY;
		}
		if (iw_image_append_page(out, &page) != IW_OK) goto done;
	}
	out->width = width;
	out->height = height;
	ok = true;

done:
	iw_arena_free(&canvas_arena);
	return ok;
}

static void iw_resize_item(iw_tool_run* run, iw_wstring name, iw_wstring path)
{
	const iw_resize_tool* t = &app.settings.resize_tool;
	iw_image image;
	iw_image rendered;
	iw_image out;
	iw_page out_page;
	iw_error error;
	iw_status status;
	iw_wstring folder;
	iw_wstring candidate;
	iw_wstring target;
	const iw_loader* loader;
	const iw_image* source;
	iw_file_temp temp;
	RECT bounds;
	int32_t width;
	int32_t height;
	uint32_t p;
	size_t k;

	iw_image_init(&image);
	iw_image_init(&rendered);
	iw_image_init(&out);

	status = iw_load_file(path, &run->scratch, run->progress, &image, &error);
	if (status == IW_CANCELLED) goto done;
	if (status != IW_OK || image.page_count == 0)
	{
		iw_tool_error(run, iw_dlg_string(&run->scratch, IDS_FAILEDTOLOAD));
		goto done;
	}

	loader = iw_loader_find(iw_utf8_to_wide(&run->scratch, image.loader_key));
	if (loader == NULL || (loader->flags & IW_LOADER_SAVE) == 0)
	{
		iw_tool_error(run, iw_dlg_string(&run->scratch, IDS_FAILEDTO_SAVE_IMAGE_TYPE));
		goto done;
	}

	/* An animated picture is rendered first (the legacy's NeedRenderForDisplay), and its frames are the pages scaled. */
	source = &image;
	if ((image.flags & IW_IMAGE_ANIMATE) != 0 && image.page_count > 1)
	{
		if (!iw_resize_render(&image, &rendered, &run->scratch))
		{
			iw_tool_error(run, iw_dlg_string(&run->scratch, IDS_FAILEDTO_SAVE_IMAGE_TYPE));
			goto done;
		}
		source = &rendered;
	}
	bounds = iw_resize_bounds(source);
	if (bounds.right <= bounds.left || bounds.bottom <= bounds.top)
	{
		iw_tool_error(run, iw_dlg_string(&run->scratch, IDS_FAILEDTO_SAVE_IMAGE_TYPE));
		goto done;
	}
	iw_resize_output_size(t, bounds.right - bounds.left, bounds.bottom - bounds.top, &width, &height);
	for (p = 0; p < source->page_count; ++p)
	{
		status = iw_scale_page(&source->pages[p], width, height, t->filter, &out.arena, &out_page, run->progress,
		                       &error);
		if (status != IW_OK)
		{
			if (status != IW_CANCELLED) iw_tool_error(run, iw_dlg_string(&run->scratch, IDS_FAILEDTO_SAVE_IMAGE_TYPE));
			goto done;
		}
		if (iw_image_append_page(&out, &out_page) != IW_OK)
		{
			iw_tool_error(run, iw_dlg_string(&run->scratch, IDS_FAILEDTO_SAVE_IMAGE_TYPE));
			goto done;
		}
	}
	out.width = width;
	out.height = height;
	out.orientation = image.orientation;
	out.x_pels_per_meter = (int32_t)t->x_pels_per_meter;
	out.y_pels_per_meter = (int32_t)t->y_pels_per_meter;
	/* A rendered picture has no metadata of its own, as the legacy's rendered image has none. */
	if (source == &image)
	{
		for (k = 0; k < 8; ++k) out.metadata[k] = image.metadata[k];
	}

	if (!iw_tool_output_folder(run, &run->scratch, &folder))
	{
		iw_tool_error(run, iw_tool_path_text(&run->scratch, IDS_FAILEDTO_CREATE_FOLDER, run->base));
		goto done;
	}
	candidate = iw_path_join(&run->scratch, folder, name);
	if (iw_tool_is_source(path, candidate))
	{
		iw_tool_error(run, iw_tool_skipped_text(&run->scratch, name));
		goto done;
	}
	if (!iw_tool_output_path(&run->scratch, folder, name, &target))
	{
		iw_tool_error(run, iw_tool_path_text(&run->scratch, IDS_FAILEDTO_CREATE_FILE, candidate));
		goto done;
	}

	if (iw_file_temp_create(&temp, target, IW_WSTR(".iw-output-"), false) != IW_OK)
	{
		iw_tool_error(run, iw_tool_path_text(&run->scratch, IDS_FAILEDTO_CREATE_FILE, target));
		goto done;
	}
	status = iw_save_image(&out, loader, &app.settings.codec, &temp, run->progress, &error);
	if (status != IW_OK)
	{
		iw_file_temp_abort(&temp);
		if (status != IW_CANCELLED)
			iw_tool_error(run, iw_tool_path_text(&run->scratch, IDS_FAILEDTO_CREATE_FILE, target));
	}
	else if (iw_file_temp_commit(&temp, run->progress) != IW_OK)
	{
		iw_tool_error(run, iw_tool_path_text(&run->scratch, IDS_FAILEDTO_CREATE_FILE, target));
	}

done:
	iw_image_free(&out);
	iw_image_free(&rendered);
	iw_image_free(&image);
}

void iw_tool_resize_run(HWND owner)
{
	const iw_tool_ops ops = {
		.title_id = IDS_TOOL_RESIZE_TITLE,
		.completed_id = IDS_TOOL_RESIZE_COMPLETED,
		.help_id = IW_HELP_TOOL_RESIZE,
		.allow_source = true,
		.selection = IW_TOOL_SELECTION_AUTO,
		.default_folder = L"Resized",
		.target = &app.settings.resize_tool.target,
		.settings = &app.settings.resize_tool,
		.create_page = iw_resize_create_page,
		.apply_page = iw_resize_apply,
		.begin = NULL,
		.end = NULL,
		.item = iw_resize_item,
	};

	iw_tool_dialog_run(owner, &ops);
}
