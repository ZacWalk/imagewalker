/* ImageWalker 2.0, 2.2 and 2.3 in C: the group, the histogram, the chip and the navigator frame of the image pane (WP9). See
   iw_frames.h. */

#include "iw_frames.h"

#include "iw_style.h"
#include "iw_ui.h"
#include "iw_commands.h"
#include "resource.h"

#include <string.h>

/* The legacy's dimensions: the info panel's histogram is 80 pixels tall and 256 bins by 100 rows; the chip is 20 pixels square;
   the navigator's frame is inset by one pixel. */
#define IW_HISTOGRAM_HEIGHT 80
#define IW_HISTOGRAM_ROWS 100
#define IW_CHIP_EXTENT 20
#define IW_NAV_INSET 1

/* Clamps rect inside bounds by moving it: right and down first when it is too far left or up, then left and up when it is too
   far right or down (the legacy ClampRect keeps the top left of a rectangle larger than its bounds). */
RECT iw_frames_clamp_rect(RECT rect, RECT bounds)
{
	const int32_t width = rect.right - rect.left;
	const int32_t height = rect.bottom - rect.top;

	if (rect.left < bounds.left) rect.left = bounds.left;
	if (rect.top < bounds.top) rect.top = bounds.top;
	if (rect.right > bounds.right) rect.left = bounds.right - width;
	if (rect.bottom > bounds.bottom) rect.top = bounds.bottom - height;
	if (rect.left < bounds.left) rect.left = bounds.left;
	if (rect.top < bounds.top) rect.top = bounds.top;
	rect.right = rect.left + width;
	rect.bottom = rect.top + height;
	return rect;
}

/* The legacy MulDivRect: each edge scaled by num over den. */
RECT iw_frames_mul_div_rect(RECT rect, iw_size num, iw_size den)
{
	RECT out;

	out.left = iw_mul_div(rect.left, num.cx, den.cx);
	out.top = iw_mul_div(rect.top, num.cy, den.cy);
	out.right = iw_mul_div(rect.right, num.cx, den.cx);
	out.bottom = iw_mul_div(rect.bottom, num.cy, den.cy);
	return out;
}

bool iw_frames_buffer(iw_surface* buffer, HDC target, RECT rect)
{
	if (rect.right <= rect.left || rect.bottom <= rect.top) return false;
	if (iw_surface_valid(buffer) && EqualRect(&buffer->clip, &rect)) return true;
	iw_surface_free(buffer);
	return iw_surface_create(buffer, target, rect);
}

void iw_frames_buffer_free(iw_surface* buffer)
{
	iw_surface_free(buffer);
}

/* ---- The group ------------------------------------------------------------------------------------------------------------ */

static RECT iw_group_render_rect(const iw_group* group)
{
	RECT r = group->base.rect;
	const int32_t pos = iw_scalar_pos(&group->grow);

	if (group->centred)
	{
		const int32_t width = r.right - r.left;
		const int32_t height = r.bottom - r.top;
		const int32_t cx = width / 10 - (width * pos) / (100 * 10);
		const int32_t cy = height / 10 - (height * pos) / (100 * 10);

		InflateRect(&r, -cx, -cy);
		return r;
	}
	r.bottom = r.top + ((r.bottom - r.top) * pos) / 100;
	r.right = r.left + ((r.right - r.left) * pos) / 100;
	return r;
}

/* The legacy FrameGroup::SetPosition: the title and the links share the top row, the frames sit under them, and the group ends
   two pixels below its frames. */
static void iw_group_layout(iw_layer* layer, RECT in)
{
	iw_group* group = (iw_group*)layer;
	RECT inner = in;
	RECT links;

	InflateRect(&inner, -IW_LAYER_PADDING_LARGE, -IW_LAYER_PADDING_LARGE);
	iw_layer_layout(&group->title.base, inner);

	links = inner;
	iw_layer_layout(&group->links.base, links);
	if (group->links.base.rect.left < group->title.base.rect.right)
	{
		links = inner;
		links.top = group->title.base.rect.bottom + IW_LAYER_PADDING;
		iw_layer_layout(&group->links.base, links);
	}

	{
		RECT frames = in;
		InflateRect(&frames, -IW_LAYER_PADDING_LARGE, -IW_LAYER_PADDING);
		frames.top = (group->title.base.rect.bottom > group->links.base.rect.bottom ? group->title.base.rect.bottom
		                                                                              : group->links.base.rect.bottom) +
		             IW_LAYER_PADDING;
		iw_layer_layout(&group->frames.base, frames);
	}

	layer->rect = in;
	layer->rect.bottom = group->frames.base.rect.bottom + IW_LAYER_PADDING;
}

static void iw_group_render(iw_layer* layer, const iw_surface* surface)
{
	iw_group* group = (iw_group*)layer;
	const iw_colours* colours = iw_style_colours();
	uint32_t i;

	if (!iw_frames_buffer(&group->buffer, surface->dc, layer->rect)) return;
	iw_surface_rect(&group->buffer, layer->rect, colours->task_frame, colours->task_background);
	for (i = 0; i < 3; ++i) iw_layer_erase(group->children[i], &group->buffer);
	for (i = 0; i < 3; ++i) iw_layer_render(group->children[i], &group->buffer);
	iw_surface_flip_alpha(&group->buffer, surface->dc, iw_group_render_rect(group), iw_scalar_pos(&group->fade));
}

static void iw_group_timer(iw_layer* layer)
{
	iw_group* group = (iw_group*)layer;
	const bool fade = iw_scalar_animate(&group->fade);
	const bool grow = iw_scalar_animate(&group->grow);

	if (fade || grow) iw_layer_invalidate(layer);
}

static void iw_group_hover_changed(iw_layer* layer, bool hover)
{
	iw_group* group = (iw_group*)layer;

	iw_scalar_set_direction(&group->fade, hover);
	iw_scalar_set_direction(&group->grow, hover);
}

static const iw_layer_ops iw_group_ops = {iw_group_layout,  NULL, iw_group_render, iw_group_timer, iw_group_hover_changed,
                                          NULL,             NULL, NULL,            NULL};

void iw_group_init(iw_group* group, iw_wstring title, bool centred)
{
	iw_layer_init(&group->base, &iw_group_ops, true, true);
	iw_text_layer_init(&group->title, title, IW_FONT_HEADING, IW_TEXT_TITLE, 0);
	iw_link_bar_init(&group->links);
	iw_array_init(&group->frames);
	iw_scalar_init(&group->fade, 0x80, 0xF0, 0x10);
	iw_scalar_init(&group->grow, 50, 100, 20);
	group->centred = centred;
	memset(&group->buffer, 0, sizeof group->buffer);
	group->children[0] = &group->title.base;
	group->children[1] = &group->links.base;
	group->children[2] = &group->frames.base;
	iw_layer_set_children(&group->base, group->children, 3);
}

void iw_group_set_title(iw_group* group, iw_wstring title)
{
	group->title.text = title;
}

void iw_group_free(iw_group* group)
{
	iw_frames_buffer_free(&group->buffer);
}

/* ---- The histogram -------------------------------------------------------------------------------------------------------- */

float iw_fast_sqrt(float value)
{
	const float original = value;
	const float half = 0.5f * value;
	int32_t bits;
	float estimate;

	memcpy(&bits, &value, sizeof bits);
	bits = 0x5f3759df - (bits >> 1);
	memcpy(&estimate, &bits, sizeof estimate);
	estimate = estimate * (1.5f - half * estimate * estimate);
	estimate = estimate * (1.5f - half * estimate * estimate);
	return original * estimate;
}

static void iw_histogram_layout(iw_layer* layer, RECT in)
{
	layer->rect = in;
	layer->rect.bottom = in.top + IW_HISTOGRAM_HEIGHT;
}

static void iw_histogram_render(iw_layer* layer, const iw_surface* surface)
{
	iw_histogram_frame* frame = (iw_histogram_frame*)layer;

	if (frame->has_page) iw_surface_page(surface, &frame->page, layer->rect);
}

static const iw_layer_ops iw_histogram_ops = {iw_histogram_layout, NULL, iw_histogram_render, NULL, NULL, NULL, NULL, NULL, NULL};

void iw_histogram_frame_init(iw_histogram_frame* frame)
{
	iw_layer_init(&frame->base, &iw_histogram_ops, false, false);
	iw_arena_init_growable(&frame->arena, 0);
	frame->has_page = false;
	memset(&frame->page, 0, sizeof frame->page);
}

void iw_histogram_frame_set(iw_histogram_frame* frame, const iw_histogram* histogram)
{
	const float max = iw_fast_sqrt((float)histogram->max);
	const float yratio = (float)IW_HISTOGRAM_ROWS / max;
	int32_t y;
	int32_t x;

	if (!frame->has_page)
	{
		iw_arena_free(&frame->arena);
		iw_arena_init_growable(&frame->arena, 0);
		if (iw_page_alloc(&frame->arena, IW_PF_32, 0, 0, 256, IW_HISTOGRAM_ROWS, &frame->page) != IW_OK) return;
		frame->has_page = true;
	}
	for (y = 0; y < IW_HISTOGRAM_ROWS; ++y)
	{
		uint32_t* line = (uint32_t*)iw_page_row(&frame->page, IW_HISTOGRAM_ROWS - 1 - y);

		for (x = 0; x < 256; ++x)
		{
			const uint32_t r = yratio * iw_fast_sqrt((float)histogram->count[0][x]) > (float)y ? 0xFFu : 0u;
			const uint32_t g = yratio * iw_fast_sqrt((float)histogram->count[1][x]) > (float)y ? 0xFFu : 0u;
			const uint32_t b = yratio * iw_fast_sqrt((float)histogram->count[2][x]) > (float)y ? 0xFFu : 0u;

			line[x] = r | (g << 8) | (b << 16) | 0xFF000000u;
		}
	}
}

void iw_histogram_frame_free(iw_histogram_frame* frame)
{
	frame->has_page = false;
	memset(&frame->page, 0, sizeof frame->page);
	iw_arena_free(&frame->arena);
}

/* ---- The chip ---------------------------------------------------------------------------------------------------------- */

static void iw_chip_layout(iw_layer* layer, RECT in)
{
	layer->rect.left = in.left;
	layer->rect.top = in.top;
	layer->rect.right = in.left + IW_CHIP_EXTENT;
	layer->rect.bottom = in.top + IW_CHIP_EXTENT;
}

static void iw_chip_erase(iw_layer* layer, const iw_surface* surface)
{
	const iw_colours* colours = iw_style_colours();
	const COLORREF fill = layer->hover ? iw_style_emphasize(colours->task_background, 32) : colours->task_background;

	iw_surface_rect(surface, layer->rect, colours->task_frame, fill);
}

static void iw_chip_render(iw_layer* layer, const iw_surface* surface)
{
	const RECT measured = iw_style_measure(IW_FONT_HEADING, IW_TEXT_NORMAL_CENTRE, IW_WSTR("+"), layer->rect);
	RECT r = layer->rect;

	r.top += ((layer->rect.bottom - layer->rect.top) - (measured.bottom - measured.top)) / 2;
	r.bottom = r.top + (measured.bottom - measured.top);
	iw_surface_text(surface, IW_WSTR("+"), r, IW_FONT_HEADING, IW_TEXT_NORMAL_CENTRE, iw_style_colours()->task_text);
}

static void iw_chip_hover_changed(iw_layer* layer, bool hover)
{
	(void)hover;
	iw_layer_invalidate(layer);
}

static bool iw_chip_down(iw_layer* layer, POINT point)
{
	if (!PtInRect(&layer->rect, point)) return false;
	iw_layer_set_tracking(layer, true);
	return true;
}

static void iw_chip_up(iw_layer* layer, POINT point)
{
	if (layer->tracking)
	{
		const bool clicked = PtInRect(&layer->rect, point);
		iw_layer_set_tracking(layer, false);
		if (clicked) iw_frame_command(ID_NAVIGATE);
	}
}

static void iw_chip_leave(iw_layer* layer)
{
	iw_layer_set_tracking(layer, false);
}

static const iw_layer_ops iw_chip_ops = {iw_chip_layout, iw_chip_erase, iw_chip_render, NULL, iw_chip_hover_changed,
                                         NULL,           iw_chip_down,  iw_chip_up,     iw_chip_leave};

void iw_chip_init(iw_chip* chip)
{
	iw_layer_init(&chip->base, &iw_chip_ops, false, true);
}

/* ---- The navigator frame -------------------------------------------------------------------------------------------------- */

static iw_size iw_nav_thumb_size(const iw_nav_source* source)
{
	iw_size size = {0, 0};

	if (source->thumb != NULL)
	{
		size.cx = source->thumb->width;
		size.cy = source->thumb->height;
	}
	return size;
}

RECT iw_nav_window_rect(const iw_nav_source* source, RECT frame)
{
	const iw_size thumb = iw_nav_thumb_size(source);
	const RECT viewport = {source->scroll.x, source->scroll.y, source->scroll.x + source->client.cx,
	                       source->scroll.y + source->client.cy};
	const RECT bounds = {0, 0, thumb.cx, thumb.cy};
	RECT r = iw_frames_mul_div_rect(viewport, thumb, source->canvas);
	if (r.right <= r.left && thumb.cx > 0) r.right = r.left + 1;
	if (r.bottom <= r.top && thumb.cy > 0) r.bottom = r.top + 1;
	r = iw_frames_clamp_rect(r, bounds);

	OffsetRect(&r, frame.left + IW_NAV_INSET, frame.top + IW_NAV_INSET);
	return r;
}

static void iw_nav_layout(iw_layer* layer, RECT in)
{
	iw_nav_frame* nav = (iw_nav_frame*)layer;
	const iw_size thumb = iw_nav_thumb_size(nav->source);
	RECT r = in;

	InflateRect(&r, -IW_NAV_INSET, -IW_NAV_INSET);
	if (nav->source->thumb != NULL)
	{
		r.left = r.right - thumb.cx;
		r.bottom = r.top + thumb.cy;
	}
	InflateRect(&r, IW_NAV_INSET, IW_NAV_INSET);
	layer->rect = r;
}

static void iw_nav_blend_outside(const iw_surface* surface, RECT image, RECT window)
{
	const COLORREF grey = RGB(128, 128, 128);

	iw_surface_blend(surface, grey, (RECT){image.left, image.top, image.right, window.top});
	iw_surface_blend(surface, grey, (RECT){image.left, window.bottom, image.right, image.bottom});
	iw_surface_blend(surface, grey, (RECT){image.left, window.top, window.left, window.bottom});
	iw_surface_blend(surface, grey, (RECT){window.right, window.top, image.right, window.bottom});
}

static void iw_nav_render(iw_layer* layer, const iw_surface* surface)
{
	iw_nav_frame* nav = (iw_nav_frame*)layer;
	const iw_colours* colours = iw_style_colours();
	const iw_size thumb = iw_nav_thumb_size(nav->source);
	RECT image;
	RECT window;
	if (nav->source->thumb == NULL || !iw_frames_buffer(&nav->buffer, surface->dc, layer->rect)) return;
	iw_surface_rect(&nav->buffer, layer->rect, colours->task_frame, colours->task_background);
	image.left = layer->rect.left + IW_NAV_INSET;
	image.top = layer->rect.top + IW_NAV_INSET;
	image.right = image.left + thumb.cx;
	image.bottom = image.top + thumb.cy;
	iw_surface_page(&nav->buffer, &nav->source->thumb->pages[0], image);
	window = iw_nav_window_rect(nav->source, layer->rect);
	{
		RECT clipped = window;
		if (clipped.left < image.left) clipped.left = image.left;
		if (clipped.top < image.top) clipped.top = image.top;
		if (clipped.right > image.right) clipped.right = image.right;
		if (clipped.bottom > image.bottom) clipped.bottom = image.bottom;
		window = clipped;
	}
	iw_nav_blend_outside(&nav->buffer, image, window);
	iw_surface_outline(&nav->buffer, window, colours->highlight);

	iw_surface_flip_alpha(&nav->buffer, surface->dc, layer->rect, iw_scalar_pos(&nav->fade));
}

/* The legacy ScrollTo: the navigation box is centred on the point, kept inside the thumbnail, and the scroll follows it. */
static void iw_nav_scroll_to(const iw_nav_source* source, LONG x, LONG y, RECT frame)
{
	const iw_size thumb = iw_nav_thumb_size(source);
	const RECT drawn = {frame.left + IW_NAV_INSET, frame.top + IW_NAV_INSET, frame.left + IW_NAV_INSET + thumb.cx,
	                    frame.top + IW_NAV_INSET + thumb.cy};
	const RECT old = iw_nav_window_rect(source, frame);
	const int32_t width = old.right - old.left;
	const int32_t height = old.bottom - old.top;
	RECT window = {x - width / 2, y - height / 2, x - width / 2 + width, y - height / 2 + height};
	POINT local;
	POINT to;

	window = iw_frames_clamp_rect(window, drawn);
	local.x = window.left - (frame.left + IW_NAV_INSET);
	local.y = window.top - (frame.top + IW_NAV_INSET);
	to.x = width < thumb.cx ? iw_mul_div(local.x, source->canvas.cx - source->client.cx, thumb.cx - width) : 0;
	to.y = height < thumb.cy ? iw_mul_div(local.y, source->canvas.cy - source->client.cy, thumb.cy - height) : 0;
	if (source->scroll_to != NULL) source->scroll_to(to);
}

static void iw_nav_mouse_move(iw_layer* layer, POINT point)
{
	iw_nav_frame* nav = (iw_nav_frame*)layer;

	if (layer->tracking) iw_nav_scroll_to(nav->source, point.x, point.y, layer->rect);
}

static void iw_nav_hover_changed(iw_layer* layer, bool hover)
{
	iw_nav_frame* nav = (iw_nav_frame*)layer;

	iw_scalar_set_direction(&nav->fade, hover);
}

static void iw_nav_timer(iw_layer* layer)
{
	iw_nav_frame* nav = (iw_nav_frame*)layer;
	if (iw_scalar_animate(&nav->fade)) iw_layer_invalidate(layer);
}

static bool iw_nav_down(iw_layer* layer, POINT point)
{
	if (!PtInRect(&layer->rect, point)) return false;
	const iw_nav_frame* nav = (const iw_nav_frame*)layer;
	iw_layer_set_tracking(layer, true);
	iw_nav_scroll_to(nav->source, point.x, point.y, layer->rect);
	return true;
}

static void iw_nav_up(iw_layer* layer, POINT point)
{
	(void)point;
	iw_layer_set_tracking(layer, false);
}

static void iw_nav_leave(iw_layer* layer)
{
	iw_layer_set_tracking(layer, false);
}

static const iw_layer_ops iw_nav_ops = {iw_nav_layout,        NULL,
                                        iw_nav_render,        iw_nav_timer,
                                        iw_nav_hover_changed, iw_nav_mouse_move,
                                        iw_nav_down,          iw_nav_up,
                                        iw_nav_leave};

void iw_nav_frame_init(iw_nav_frame* nav, const iw_nav_source* source)
{
	iw_layer_init(&nav->base, &iw_nav_ops, true, true);
	iw_scalar_init(&nav->fade, 0xA0, 0xF0, 0x10);
	memset(&nav->buffer, 0, sizeof nav->buffer);
	nav->source = source;
}

void iw_nav_frame_free(iw_nav_frame* nav)
{
	iw_frames_buffer_free(&nav->buffer);
}
