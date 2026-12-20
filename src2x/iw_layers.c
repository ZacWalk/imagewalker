/* ImageWalker 2.0, 2.2 and 2.3 in C: the overlay framework of the image pane (WP9). See iw_layers.h. */

#include "iw_layers.h"

#include "iw_image.h"
#include "iw_toolbar.h"
#include "iw_ui.h"

#include <commctrl.h>
#include <string.h>

/* The window the layers invalidate and capture for. */
static HWND iw_layers_window;

/* The legacy's FrameLinkBar padding, and FrameButtonBar's glyph box and glyph (16 pixels in a 24 pixel box). */
#define IW_LINK_BAR_PADDING 4
#define IW_GLYPH_SIZE 16
#define IW_GLYPH_PADDING 4
#define IW_GLYPH_BOX (IW_GLYPH_SIZE + IW_GLYPH_PADDING * 2)
/* The check box square and the gap before its caption (FrameCheckBox). */
#define IW_CHECK_SIZE 14
#define IW_CHECK_GAP 16
/* The slider's handle half-width and the margin each side of its track (FrameSlider::HandleSize and the deflate). */
#define IW_SLIDER_HANDLE 4
#define IW_SLIDER_HEIGHT 18

void iw_layers_bind(HWND window)
{
	iw_layers_window = window;
}

void iw_layer_init(iw_layer* layer, const iw_layer_ops* ops, bool layered, bool hoverable)
{
	memset(layer, 0, sizeof *layer);
	layer->ops = ops;
	layer->visible = true;
	layer->layered = layered;
	layer->hoverable = hoverable;
}

void iw_layer_set_children(iw_layer* layer, iw_layer** children, uint32_t count)
{
	layer->children = children;
	layer->child_count = count;
}

void iw_layer_invalidate(const iw_layer* layer)
{
	RECT rect = layer->rect;

	if (iw_layers_window == NULL || !IsWindow(iw_layers_window)) return;
	InflateRect(&rect, 1, 1);
	InvalidateRect(iw_layers_window, &rect, FALSE);
}

void iw_layer_set_visible(iw_layer* layer, bool visible)
{
	if (layer->visible == visible) return;
	layer->visible = visible;
	iw_layer_invalidate(layer);
}

void iw_layer_set_tracking(iw_layer* layer, bool tracking)
{
	if (layer->tracking == tracking) return;
	layer->tracking = tracking;
	if (tracking)
	{
		if (iw_layers_window != NULL) SetCapture(iw_layers_window);
	}
	else if (iw_layers_window != NULL && GetCapture() == iw_layers_window)
	{
		ReleaseCapture();
	}
	iw_layer_invalidate(layer);
}

bool iw_layer_contains(const iw_layer* layer, POINT point)
{
	return layer->visible && PtInRect(&layer->rect, point);
}

/* ---- The tree passes ---------------------------------------------------------------------------------------------------- */

void iw_layer_layout(iw_layer* layer, RECT in)
{
	if (!layer->visible) return;
	if (layer->ops != NULL && layer->ops->layout != NULL)
	{
		layer->ops->layout(layer, in);
		return;
	}
	/* The legacy Frame::SetPosition: the rectangle's top edge, with no height. */
	layer->rect = in;
	layer->rect.bottom = layer->rect.top;
}

void iw_layer_erase(iw_layer* layer, const iw_surface* surface)
{
	uint32_t i;

	if (!layer->visible) return;
	if (layer->ops != NULL && layer->ops->erase != NULL) layer->ops->erase(layer, surface);
	if (layer->layered) return;
	for (i = 0; i < layer->child_count; ++i) iw_layer_erase(layer->children[i], surface);
}

void iw_layer_render(iw_layer* layer, const iw_surface* surface)
{
	uint32_t i;

	if (!layer->visible) return;
	if (layer->ops != NULL && layer->ops->render != NULL) layer->ops->render(layer, surface);
	if (layer->layered) return;
	for (i = 0; i < layer->child_count; ++i) iw_layer_render(layer->children[i], surface);
}

void iw_layer_timer(iw_layer* layer)
{
	uint32_t i;

	if (layer->ops != NULL && layer->ops->timer != NULL) layer->ops->timer(layer);
	for (i = 0; i < layer->child_count; ++i) iw_layer_timer(layer->children[i]);
}

void iw_layer_mouse_move(iw_layer* layer, POINT point)
{
	uint32_t i;

	if (!layer->visible) return;
	if (layer->hoverable)
	{
		const bool inside = PtInRect(&layer->rect, point) != FALSE;

		if (inside != layer->hover)
		{
			layer->hover = inside;
			iw_layer_invalidate(layer);
			if (layer->ops != NULL && layer->ops->hover_changed != NULL) layer->ops->hover_changed(layer, inside);
		}
	}
	if (layer->ops != NULL && layer->ops->mouse_move != NULL) layer->ops->mouse_move(layer, point);
	for (i = 0; i < layer->child_count; ++i) iw_layer_mouse_move(layer->children[i], point);
}

void iw_layer_mouse_leave(iw_layer* layer)
{
	uint32_t i;

	if (layer->hoverable && layer->hover)
	{
		layer->hover = false;
		iw_layer_invalidate(layer);
		if (layer->ops != NULL && layer->ops->hover_changed != NULL) layer->ops->hover_changed(layer, false);
	}
	if (layer->ops != NULL && layer->ops->mouse_leave != NULL) layer->ops->mouse_leave(layer);
	for (i = 0; i < layer->child_count; ++i) iw_layer_mouse_leave(layer->children[i]);
}

bool iw_layer_button_down(iw_layer* layer, POINT point)
{
	bool handled = false;
	uint32_t i;

	if (!layer->visible) return false;
	handled = PtInRect(&layer->rect, point) != FALSE;
	if (layer->ops != NULL && layer->ops->button_down != NULL) layer->ops->button_down(layer, point);
	for (i = 0; i < layer->child_count; ++i)
	{
		if (iw_layer_button_down(layer->children[i], point)) handled = true;
	}
	return handled;
}

void iw_layer_button_up(iw_layer* layer, POINT point)
{
	uint32_t i;

	if (!layer->visible) return;
	if (layer->ops != NULL && layer->ops->button_up != NULL) layer->ops->button_up(layer, point);
	for (i = 0; i < layer->child_count; ++i) iw_layer_button_up(layer->children[i], point);
}

/* ---- Animation ----------------------------------------------------------------------------------------------------------- */

void iw_scalar_init(iw_scalar* scalar, int32_t min, int32_t max, int32_t speed)
{
	scalar->min = min;
	scalar->max = max;
	scalar->speed = speed;
	scalar->step = 0;
	scalar->pos = min;
}

bool iw_scalar_animate(iw_scalar* scalar)
{
	const int32_t old = scalar->pos;

	if (scalar->step > 0)
	{
		scalar->pos = scalar->pos + scalar->step < scalar->max ? scalar->pos + scalar->step : scalar->max;
		if (scalar->pos == scalar->max) scalar->step = 0;
	}
	else if (scalar->step < 0)
	{
		scalar->pos = scalar->pos + scalar->step > scalar->min ? scalar->pos + scalar->step : scalar->min;
		if (scalar->pos == scalar->min) scalar->step = 0;
	}
	return old != scalar->pos;
}

void iw_scalar_set_direction(iw_scalar* scalar, bool towards_max)
{
	scalar->step = scalar->speed * (towards_max ? 2 : -1);
	iw_scalar_animate(scalar);
}

int32_t iw_scalar_pos(const iw_scalar* scalar)
{
	return scalar->pos;
}

/* ---- Text and links ------------------------------------------------------------------------------------------------------ */

static iw_font iw_text_current_font(const iw_text_layer* text)
{
	return text->command != 0 && text->base.hover ? text->hover_font : text->font;
}

static void iw_text_layout(iw_layer* layer, RECT in)
{
	iw_text_layer* text = (iw_text_layer*)layer;
	const RECT bounds = {0, 0, in.right - in.left, 1000};
	const RECT measured = iw_style_measure(iw_text_current_font(text), text->style, text->text, bounds);
	const int32_t cx = measured.right - measured.left;
	const int32_t cy = measured.bottom - measured.top;

	if (cx == 0 || cy == 0)
	{
		layer->rect = in;
		layer->rect.right = layer->rect.left;
		layer->rect.bottom = layer->rect.top;
		return;
	}
	layer->rect.left = in.left;
	layer->rect.top = in.top;
	layer->rect.right = in.left + cx;
	layer->rect.bottom = in.top + cy;
}

static void iw_text_render(iw_layer* layer, const iw_surface* surface)
{
	iw_text_layer* text = (iw_text_layer*)layer;

	iw_surface_text(surface, text->text, layer->rect, iw_text_current_font(text), text->style,
	                iw_style_colours()->task_text);
}

static void iw_text_mouse_move(iw_layer* layer, POINT point)
{
	(void)point;
	if (((iw_text_layer*)layer)->command != 0 && layer->hover) SetCursor(iw_style_cursor(IW_CURSOR_LINK));
}

static void iw_text_button_up(iw_layer* layer, POINT point)
{
	const iw_text_layer* text = (const iw_text_layer*)layer;

	if (text->command != 0 && PtInRect(&layer->rect, point)) iw_frame_command(text->command);
}

static void iw_text_hover_changed(iw_layer* layer, bool hover)
{
	(void)hover;
	iw_layer_invalidate(layer);
}

static const iw_layer_ops iw_text_ops = {
    iw_text_layout, NULL, iw_text_render, NULL, iw_text_hover_changed, iw_text_mouse_move, NULL, iw_text_button_up, NULL};

void iw_text_layer_init(iw_text_layer* text, iw_wstring value, iw_font font, iw_text_style style, uint32_t command)
{
	iw_layer_init(&text->base, &iw_text_ops, false, command != 0);
	text->text = value;
	text->font = command != 0 ? IW_FONT_LINK : font;
	text->hover_font = IW_FONT_LINK_HOVER;
	text->style = style;
	text->command = command;
}

/* ---- The link bar ----------------------------------------------------------------------------------------------------- */

static void iw_link_bar_layout(iw_layer* layer, RECT in)
{
	RECT r = in;
	int32_t bottom = in.top;
	int32_t left = in.right;
	uint32_t i;

	layer->rect = in;
	for (i = 0; i < layer->child_count; ++i)
	{
		iw_layer* child = layer->children[i];
		int32_t shift;

		if (child->ops != NULL && child->ops->layout != NULL) child->ops->layout(child, r);
		shift = r.right - child->rect.right;
		OffsetRect(&child->rect, shift, 0);
		left = child->rect.left - IW_LINK_BAR_PADDING * 2;
		r.right = left;
		if (child->rect.bottom > bottom) bottom = child->rect.bottom;
	}
	layer->rect.left = left;
	layer->rect.bottom = bottom;
}

static void iw_link_bar_erase(iw_layer* layer, const iw_surface* surface)
{
	uint32_t i;

	for (i = 1; i < layer->child_count; ++i)
	{
		const int32_t x = layer->children[i]->rect.right + IW_LINK_BAR_PADDING;

		iw_surface_line(surface, x, layer->rect.top, x, layer->rect.bottom, iw_style_colours()->task_text, 0);
	}
}

static const iw_layer_ops iw_link_bar_ops = {iw_link_bar_layout, iw_link_bar_erase, NULL, NULL, NULL, NULL, NULL, NULL, NULL};

void iw_link_bar_init(iw_link_bar* bar)
{
	iw_layer_init(&bar->base, &iw_link_bar_ops, false, false);
}

/* ---- The array ------------------------------------------------------------------------------------------------------------ */

static void iw_array_layout(iw_layer* layer, RECT in)
{
	RECT r = in;
	uint32_t i;

	layer->rect = in;
	for (i = 0; i < layer->child_count; ++i)
	{
		iw_layer* child = layer->children[i];

		if (!child->visible) continue;
		iw_layer_layout(child, r);
		r.top = child->rect.bottom + IW_LAYER_PADDING;
	}
	layer->rect.bottom = r.top;
}

static const iw_layer_ops iw_array_ops = {iw_array_layout, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL};

void iw_array_init(iw_array* array)
{
	iw_layer_init(&array->base, &iw_array_ops, false, false);
}

/* ---- The glyph button and its row ---------------------------------------------------------------------------------------- */

static void iw_glyph_button_layout(iw_layer* layer, RECT in)
{
	layer->rect = in;
	layer->rect.left = in.right - IW_GLYPH_BOX;
	layer->rect.top = in.bottom - IW_GLYPH_BOX;
}

static void iw_glyph_button_render(iw_layer* layer, const iw_surface* surface)
{
	const iw_glyph_button* button = (const iw_glyph_button*)layer;
	const int32_t offset = layer->tracking ? 1 : 0;
	HIMAGELIST glyphs = iw_toolbar_glyphs();

	if (glyphs == NULL || !iw_surface_valid(surface)) return;
	ImageList_Draw(glyphs, button->glyph, surface->dc, layer->rect.left + IW_GLYPH_PADDING + offset,
	               layer->rect.top + IW_GLYPH_PADDING + offset, ILD_NORMAL);
}

static void iw_glyph_button_erase(iw_layer* layer, const iw_surface* surface)
{
	const COLORREF highlight = iw_style_colours()->highlight;

	if (layer->hover || layer->tracking)
	{
		iw_surface_rect(surface, layer->rect, iw_style_emphasize(highlight, 32), highlight);
	}
}

static void iw_glyph_button_mouse_move(iw_layer* layer, POINT point)
{
	(void)point;
	if (layer->hover) SetCursor(iw_style_cursor(IW_CURSOR_LINK));
}

static bool iw_glyph_button_down(iw_layer* layer, POINT point)
{
	if (PtInRect(&layer->rect, point)) iw_layer_set_tracking(layer, true);
	return false;
}

static void iw_glyph_button_up(iw_layer* layer, POINT point)
{
	const iw_glyph_button* button = (const iw_glyph_button*)layer;

	if (layer->tracking)
	{
		if (PtInRect(&layer->rect, point)) iw_frame_command(button->command);
		iw_layer_set_tracking(layer, false);
	}
}

static void iw_glyph_button_leave(iw_layer* layer)
{
	iw_layer_set_tracking(layer, false);
}

static const iw_layer_ops iw_glyph_button_ops = {
    iw_glyph_button_layout, iw_glyph_button_erase, iw_glyph_button_render, NULL, NULL, iw_glyph_button_mouse_move,
    iw_glyph_button_down,   iw_glyph_button_up,    iw_glyph_button_leave};

void iw_glyph_button_init(iw_glyph_button* button, int32_t glyph, uint32_t command)
{
	iw_layer_init(&button->base, &iw_glyph_button_ops, false, true);
	button->glyph = glyph;
	button->command = command;
}

static void iw_glyph_row_layout(iw_layer* layer, RECT in)
{
	RECT r = in;
	int32_t left = in.right;
	int32_t top = in.bottom;
	uint32_t i;

	layer->rect = in;
	for (i = 0; i < layer->child_count; ++i)
	{
		iw_layer* child = layer->children[i];

		if (child->ops != NULL && child->ops->layout != NULL) child->ops->layout(child, r);
		left = child->rect.left;
		r.right = left;
		if (child->rect.top < top) top = child->rect.top;
	}
	layer->rect.left = left;
	layer->rect.top = top;
}

static const iw_layer_ops iw_glyph_row_ops = {iw_glyph_row_layout, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL};

void iw_glyph_row_init(iw_glyph_row* row)
{
	iw_layer_init(&row->base, &iw_glyph_row_ops, false, false);
}

/* ---- The check box -------------------------------------------------------------------------------------------------------- */

static void iw_check_box_layout(iw_layer* layer, RECT in)
{
	iw_check_box* box = (iw_check_box*)layer;
	RECT text = in;
	RECT measured;

	text.left += IW_CHECK_GAP;
	measured = iw_style_measure(IW_FONT_STANDARD, IW_TEXT_NORMAL, box->caption, text);
	layer->rect = in;
	layer->rect.bottom = in.top + (measured.bottom - measured.top) + 4;
}

static void iw_check_box_render(iw_layer* layer, const iw_surface* surface)
{
	const iw_check_box* box = (const iw_check_box*)layer;
	RECT square = {layer->rect.left, layer->rect.top, layer->rect.left + IW_CHECK_SIZE, layer->rect.top + IW_CHECK_SIZE};
	RECT text = layer->rect;
	UINT state = DFCS_BUTTONCHECK | DFCS_FLAT;

	if (!iw_surface_valid(surface)) return;
	if (*box->value) state |= DFCS_CHECKED;
	DrawFrameControl(surface->dc, &square, DFC_BUTTON, state);
	text.left += IW_CHECK_GAP;
	iw_surface_text(surface, box->caption, text, IW_FONT_STANDARD, IW_TEXT_NORMAL, iw_style_colours()->task_text);
}

static void iw_check_box_up(iw_layer* layer, POINT point)
{
	iw_check_box* box = (iw_check_box*)layer;

	if (!PtInRect(&layer->rect, point)) return;
	*box->value = !*box->value;
	iw_layer_invalidate(layer);
	if (box->changed != NULL) box->changed(box->ctx);
}

static const iw_layer_ops iw_check_box_ops = {iw_check_box_layout, NULL, iw_check_box_render, NULL, NULL, NULL, NULL,
                                              iw_check_box_up,     NULL};

void iw_check_box_init(iw_check_box* box, iw_wstring caption, bool* value, void (*changed)(void* ctx), void* ctx)
{
	iw_layer_init(&box->base, &iw_check_box_ops, false, false);
	box->caption = caption;
	box->value = value;
	box->changed = changed;
	box->ctx = ctx;
}

/* ---- The slider -------------------------------------------------------------------------------------------------------- */

static int32_t iw_slider_clamp(int32_t value, int32_t min, int32_t max)
{
	return value < min ? min : value > max ? max : value;
}

/* The handle for the position, over the track (the legacy GetHoverRect). */
static RECT iw_slider_handle_rect(const iw_slider* slider)
{
	const int32_t value = iw_slider_clamp(slider->pos, slider->min, slider->max);
	const int32_t x = slider->track.left +
	                  iw_mul_div(slider->track.right - slider->track.left, value - slider->min,
	                             slider->max - slider->min);
	const int32_t y = (slider->track.top + slider->track.bottom) / 2;
	const int32_t half_height = (slider->track.bottom - slider->track.top) / 2;
	RECT handle;

	handle.left = x - IW_SLIDER_HANDLE;
	handle.right = x + IW_SLIDER_HANDLE;
	handle.top = y - half_height;
	handle.bottom = y + half_height;
	return handle;
}

static void iw_slider_layout(iw_layer* layer, RECT in)
{
	iw_slider* slider = (iw_slider*)layer;

	layer->rect = in;
	layer->rect.bottom = in.top + IW_SLIDER_HEIGHT;
	slider->track = layer->rect;
	slider->track.left += IW_SLIDER_HANDLE * 2;
	slider->track.right -= IW_SLIDER_HANDLE * 2;
	slider->track.top += 1;
	slider->track.bottom -= 1;
	slider->handle = iw_slider_handle_rect(slider);
}

static void iw_slider_render(iw_layer* layer, const iw_surface* surface)
{
	const iw_slider* slider = (const iw_slider*)layer;
	const int32_t y = (layer->rect.top + layer->rect.bottom) / 2;
	RECT bar = {slider->track.left, y - 2, slider->track.right, y + 2};
	const iw_colours* colours = iw_style_colours();
	COLORREF handle_colour = layer->hover ? colours->highlight : colours->face;

	InflateRect(&bar, -1, -1);
	iw_surface_rect(surface, bar, iw_style_emphasize(colours->task_background, 64),
	                iw_style_emphasize(colours->task_background, 32));
	iw_surface_rect(surface, slider->handle, iw_style_emphasize(handle_colour, 32), handle_colour);
}

static void iw_slider_set_device_position(iw_slider* slider, POINT point)
{
	const int32_t value = iw_mul_div(point.x - slider->track.left, slider->max - slider->min,
	                                 slider->track.right - slider->track.left);

	iw_slider_set_pos(slider, slider->min + value, true);
	slider->base.hover = PtInRect(&slider->handle, point) != FALSE;
	if (slider->changed != NULL) slider->changed(slider->ctx, slider->pos);
}

static void iw_slider_mouse_move(iw_layer* layer, POINT point)
{
	iw_slider* slider = (iw_slider*)layer;
	const bool hover = PtInRect(&slider->handle, point) != FALSE;

	if (hover != layer->hover)
	{
		layer->hover = hover;
		iw_layer_invalidate(layer);
	}
	if (layer->hover) SetCursor(iw_style_cursor(IW_CURSOR_LEFT_RIGHT));
	if (layer->tracking) iw_slider_set_device_position(slider, point);
}

static bool iw_slider_down(iw_layer* layer, POINT point)
{
	iw_slider* slider = (iw_slider*)layer;

	if (!PtInRect(&layer->rect, point)) return false;
	iw_layer_set_tracking(layer, true);
	iw_slider_set_device_position(slider, point);
	return true;
}

static void iw_slider_up(iw_layer* layer, POINT point)
{
	(void)point;
	iw_layer_set_tracking(layer, false);
}

static void iw_slider_leave(iw_layer* layer)
{
	iw_layer_set_tracking(layer, false);
	if (layer->hover)
	{
		layer->hover = false;
		iw_layer_invalidate(layer);
	}
}

static const iw_layer_ops iw_slider_ops = {iw_slider_layout, NULL, iw_slider_render, NULL, NULL, iw_slider_mouse_move,
                                           iw_slider_down,   iw_slider_up,           iw_slider_leave};

void iw_slider_init(iw_slider* slider, int32_t min, int32_t max, int32_t pos, void (*changed)(void* ctx, int32_t pos),
                    void* ctx)
{
	iw_layer_init(&slider->base, &iw_slider_ops, false, false);
	slider->min = min;
	slider->max = max;
	slider->pos = pos;
	slider->changed = changed;
	slider->ctx = ctx;
}

void iw_slider_set_pos(iw_slider* slider, int32_t pos, bool redraw)
{
	const int32_t existing = slider->pos;

	slider->pos = iw_slider_clamp(pos, slider->min, slider->max);
	if (existing != slider->pos && redraw)
	{
		iw_layer_invalidate(&slider->base);
		slider->handle = iw_slider_handle_rect(slider);
	}
}
