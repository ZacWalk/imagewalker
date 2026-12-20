/* ImageWalker 2.3's controls strip (the legacy FrameImageCtrl and FrameScale): at the bottom right of the pane, a "Scale:" slider
   with the zoom readout beside it, and four glyph buttons (Show, Rotate Left, Rotate Right and Edit). The strip is layered: it
   paints into a buffer of its own and blends it in, growing from its bottom right corner and fading from 0xA0 to 0xF0, both on
   hover. It is one static state of this module, shown when the release's controls are the strip and a picture is shown. */

#include "iw_frames.h"
#include "resource.h"

#include "iw_style.h"
#include "iw_ui.h"

#include <string.h>

/* The strip's margins and the readout's widest width, the legacy's FrameImageCtrl and FrameScale numbers. */
#define IW_STRIP_PADDING 4
#define IW_STRIP_GAP 2
#define IW_STRIP_SLIDER_MAX_WIDTH 250
#define IW_STRIP_SCALE_HEIGHT 16
#define IW_STRIP_BUTTON_COUNT 4
#define IW_STRIP_SCALE_TITLE "Scale:"

/* The glyphs of the four buttons (ViewIcons.h's ImageIndex values). */
#define IW_STRIP_SHOW_GLYPH 51
#define IW_STRIP_ROTATE_LEFT_GLYPH 83
#define IW_STRIP_ROTATE_RIGHT_GLYPH 84
#define IW_STRIP_EDIT_GLYPH 88

/* The zoom slider's range (FrameSlider's defaults: 10 to 500) and the readout's width limit. */
#define IW_STRIP_SLIDER_MIN 10
#define IW_STRIP_SLIDER_MAX 500
#define IW_STRIP_TEXT_CHARS 32

typedef struct iw_strip_state
{
	iw_layer base;
	iw_layer scale;
	iw_text_layer title;
	iw_slider slider;
	iw_text_layer readout;
	iw_glyph_row links;
	iw_glyph_button buttons[IW_STRIP_BUTTON_COUNT];
	iw_layer* scale_items[3];
	iw_layer* link_items[IW_STRIP_BUTTON_COUNT];
	iw_layer* items[2];
	iw_scalar fade;
	iw_scalar grow;
	iw_surface buffer;
	iw_arena text;
} iw_strip_state;

static iw_strip_state iw_strip;

/* The zoom percentage the slider sets (the pane's zoom, through its SetScale). */
void iw_image_pane_set_percent(int32_t percent);

static void iw_strip_slider_changed(void* ctx, int32_t pos)
{
	(void)ctx;
	iw_image_pane_set_percent(pos);
}

/* FrameScale::SetPosition: the title, the slider and the readout across the rectangle, as wide as the title says. */
static void iw_scale_layout(iw_layer* layer, RECT in)
{
	const RECT title_bounds = {0, 0, 100, 1000};
	const RECT measured = iw_style_measure(IW_FONT_STANDARD, IW_TEXT_NORMAL, IW_WSTR(IW_STRIP_SCALE_TITLE), title_bounds);
	const int32_t cx_title = measured.right - measured.left;
	const int32_t cx_text = cx_title;
	RECT title = {in.left, in.top + IW_LAYER_PADDING, in.left + cx_title, in.bottom};
	RECT slider = {in.left + cx_title, in.top, in.right - cx_text, in.bottom};
	RECT delay = {in.right - cx_text, in.top + IW_LAYER_PADDING, in.right, in.bottom};

	iw_layer_layout(&iw_strip.title.base, title);
	iw_layer_layout(&iw_strip.slider.base, slider);
	iw_layer_layout(&iw_strip.readout.base, delay);
	iw_strip.readout.base.rect.right = iw_strip.readout.base.rect.left + cx_text;
	layer->rect = in;
	layer->rect.bottom = layer->rect.top + IW_STRIP_SCALE_HEIGHT;
}

static const iw_layer_ops iw_scale_ops = {iw_scale_layout, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL};

/* FrameImageCtrl::SetPosition: the strip is the area inside the padding; its buttons sit at its bottom right, and the scale takes
   up to 250 pixels to the left of them. The box is the scale's top left, out to the pane's edges. */
static void iw_strip_layout(iw_layer* layer, RECT in)
{
	RECT r = in;
	RECT scale;

	InflateRect(&r, -IW_STRIP_PADDING, -IW_STRIP_PADDING);
	layer->rect = r;
	iw_layer_layout(&iw_strip.links.base, r);

	scale = r;
	scale.right = iw_strip.links.base.rect.left - IW_STRIP_GAP;
	scale.top = iw_strip.links.base.rect.top;
	{
		const int32_t cx = (scale.right - scale.left) < IW_STRIP_SLIDER_MAX_WIDTH ? (scale.right - scale.left)
		                                                                          : IW_STRIP_SLIDER_MAX_WIDTH;
		scale.left = scale.right - cx;
	}
	if (iw_strip.scale.visible) iw_layer_layout(&iw_strip.scale, scale);

	layer->rect.left = iw_strip.scale.visible ? scale.left : iw_strip.links.base.rect.left;
	layer->rect.top = iw_strip.links.base.rect.top;
	InflateRect(&layer->rect, IW_STRIP_PADDING, IW_STRIP_PADDING);
}

static void iw_strip_render(iw_layer* layer, const iw_surface* surface)
{
	const iw_colours* colours = iw_style_colours();
	RECT out = layer->rect;
	int32_t pos;

	if (!iw_frames_buffer(&iw_strip.buffer, surface->dc, layer->rect)) return;
	iw_surface_rect(&iw_strip.buffer, layer->rect, colours->task_frame, colours->task_background);
	iw_layer_erase(&iw_strip.scale, &iw_strip.buffer);
	iw_layer_erase(&iw_strip.links.base, &iw_strip.buffer);
	iw_layer_render(&iw_strip.scale, &iw_strip.buffer);
	iw_layer_render(&iw_strip.links.base, &iw_strip.buffer);

	pos = iw_scalar_pos(&iw_strip.grow);
	out.top = out.bottom - ((out.bottom - out.top) * pos) / 100;
	out.left = out.right - ((out.right - out.left) * pos) / 100;
	iw_surface_flip_alpha(&iw_strip.buffer, surface->dc, out, iw_scalar_pos(&iw_strip.fade));
}

static void iw_strip_timer(iw_layer* layer)
{
	const bool fade = iw_scalar_animate(&iw_strip.fade);
	const bool grow = iw_scalar_animate(&iw_strip.grow);

	if (fade || grow) iw_layer_invalidate(layer);
}

static void iw_strip_hover_changed(iw_layer* layer, bool hover)
{
	(void)layer;
	iw_scalar_set_direction(&iw_strip.fade, hover);
	iw_scalar_set_direction(&iw_strip.grow, hover);
}

static const iw_layer_ops iw_strip_ops = {iw_strip_layout, NULL, iw_strip_render, iw_strip_timer, iw_strip_hover_changed,
                                          NULL,           NULL,  NULL,           NULL};

void iw_controls_init(void)
{
	static const struct
	{
		int32_t glyph;
		uint32_t command;
	} buttons[IW_STRIP_BUTTON_COUNT] = {
	    {IW_STRIP_SHOW_GLYPH, ID_VIEW_IMAGEFULLSCREEN},
	    {IW_STRIP_ROTATE_LEFT_GLYPH, ID_EDIT_ROTATELEFT},
	    {IW_STRIP_ROTATE_RIGHT_GLYPH, ID_EDIT_ROTATERIGHT},
	    {IW_STRIP_EDIT_GLYPH, ID_VIEW_EDIT},
	};
	uint32_t i;

	memset(&iw_strip, 0, sizeof iw_strip);
	iw_layer_init(&iw_strip.base, &iw_strip_ops, true, true);
	iw_layer_init(&iw_strip.scale, &iw_scale_ops, false, false);
	iw_text_layer_init(&iw_strip.title, IW_WSTR(IW_STRIP_SCALE_TITLE), IW_FONT_STANDARD, IW_TEXT_NORMAL, 0);
	iw_slider_init(&iw_strip.slider, IW_STRIP_SLIDER_MIN, IW_STRIP_SLIDER_MAX, 0, iw_strip_slider_changed, NULL);
	iw_text_layer_init(&iw_strip.readout, IW_WSTR(""), IW_FONT_LINK, IW_TEXT_SINGLE_LINE, ID_SCALE_TOGGLE);
	iw_glyph_row_init(&iw_strip.links);
	for (i = 0; i < IW_STRIP_BUTTON_COUNT; ++i)
	{
		iw_glyph_button_init(&iw_strip.buttons[i], buttons[i].glyph, buttons[i].command);
		iw_strip.link_items[i] = &iw_strip.buttons[i].base;
	}
	iw_layer_set_children(&iw_strip.links.base, iw_strip.link_items, IW_STRIP_BUTTON_COUNT);
	iw_strip.scale_items[0] = &iw_strip.title.base;
	iw_strip.scale_items[1] = &iw_strip.slider.base;
	iw_strip.scale_items[2] = &iw_strip.readout.base;
	iw_layer_set_children(&iw_strip.scale, iw_strip.scale_items, 3);
	iw_strip.items[0] = &iw_strip.scale;
	iw_strip.items[1] = &iw_strip.links.base;
	iw_layer_set_children(&iw_strip.base, iw_strip.items, 2);
	iw_scalar_init(&iw_strip.fade, 0xA0, 0xF0, 0x10);
	iw_scalar_init(&iw_strip.grow, 50, 100, 20);
	iw_arena_init_growable(&iw_strip.text, 0);
}

void iw_controls_free(void)
{
	iw_frames_buffer_free(&iw_strip.buffer);
	iw_arena_free(&iw_strip.text);
}

iw_layer* iw_controls_layer(void)
{
	return &iw_strip.base;
}

/* OnScaleChange: the readout shows the zoom's text, "Fit", "Fill", "Up", "Down" or "n%", and the slider moves nowhere (the legacy
   never moves its handle from the zoom). */
void iw_controls_set_scale_text(iw_wstring text)
{
	iw_strip.readout.text = iw_arena_wstring(&iw_strip.text, text);
}

void iw_controls_set_scale_visible(bool visible)
{
	iw_layer_set_visible(&iw_strip.scale, visible);
}

/* The 2.3 controls' attach entry (iw_release_ops.h, image_controls). The strip has no window of its own: it paints in the pane,
   whose layers the pane makes when it is created. The entry therefore has nothing to make. */
iw_status iw_image_controls_attach(HWND frame)
{
	(void)frame;
	return IW_OK;
}
