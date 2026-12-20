/* ImageWalker 2.3's walker, shown in an empty pane (the legacy FrameImageWalker, FrameHelp, FrameMood and FrameTip): a group with
   the start text and the help command, the Mood group with its slider and the black options, and a group with one random tip.
   The three groups grow about their centres, as the legacy does. The walker is one static state of this module (iw_frames.h). */

#include "iw_app.h"
#include "iw_frames.h"
#include "iw_style.h"
#include "iw_toolbar.h"
#include "iw_ui.h"
#include "resource.h"

#include <commctrl.h>
#include <stdlib.h>
#include <string.h>

/* The walker's margins (FrameImageWalker::SetPosition deflates by 20 across and 10 down, then again by the same), the glyph of
   the help bullet (ImageIndex::Help), the tips (IDS_TIP1 to IDS_TIP6) and the bullet's indent (the glyph and its gap). */
#define IW_WALKER_MARGIN_X 20
#define IW_WALKER_MARGIN_Y 10
#define IW_WALKER_HELP_GLYPH 25
#define IW_WALKER_TIP_COUNT 6
#define IW_WALKER_BULLET_INDENT 18
#define IW_WALKER_TEXT_CHARS 512

/* A bullet: a glyph at the left and a link after it (the legacy FrameBullet and FrameCommand). */
typedef struct iw_bullet
{
	iw_layer base;
	iw_text_layer text;
	iw_layer* children[1];
	int32_t glyph;
} iw_bullet;

typedef struct iw_walker_state
{
	iw_layer base;
	iw_group help;
	iw_group mood;
	iw_group tip;
	iw_text_layer start;
	iw_bullet bullet;
	iw_text_layer tip_text;
	iw_slider mood_slider;
	iw_check_box black_background;
	iw_check_box black_skin;
	iw_layer* items[3];
	iw_layer* help_items[2];
	iw_layer* mood_items[3];
	iw_layer* tip_items[1];
	iw_arena text;
} iw_walker_state;

static iw_walker_state iw_walker;

static void iw_bullet_layout(iw_layer* layer, RECT in)
{
	iw_bullet* bullet = (iw_bullet*)layer;
	RECT r = in;

	r.left += IW_WALKER_BULLET_INDENT;
	iw_layer_layout(&bullet->text.base, r);
	layer->rect.left = in.left;
	layer->rect.top = bullet->text.base.rect.top;
	layer->rect.right = bullet->text.base.rect.right;
	layer->rect.bottom = bullet->text.base.rect.bottom;
}

static void iw_bullet_render(iw_layer* layer, const iw_surface* surface)
{
	const iw_bullet* bullet = (const iw_bullet*)layer;
	HIMAGELIST glyphs = iw_toolbar_glyphs();

	if (glyphs != NULL && iw_surface_valid(surface))
	{
		ImageList_Draw(glyphs, bullet->glyph, surface->dc, layer->rect.left, layer->rect.top, ILD_NORMAL);
	}
}

static const iw_layer_ops iw_bullet_ops = {iw_bullet_layout, NULL, iw_bullet_render, NULL, NULL, NULL, NULL, NULL, NULL};

static void iw_bullet_init(iw_bullet* bullet, iw_wstring text, int32_t glyph, uint32_t command)
{
	iw_layer_init(&bullet->base, &iw_bullet_ops, false, false);
	iw_text_layer_init(&bullet->text, text, IW_FONT_LINK, IW_TEXT_SINGLE_LINE, command);
	bullet->children[0] = &bullet->text.base;
	iw_layer_set_children(&bullet->base, bullet->children, 1);
	bullet->glyph = glyph;
}

/* The mood palette and the black options change the whole window's colours (the legacy SetMood and InvalidateApplication). */
static void iw_walker_repaint_palette(void)
{
	iw_style_set_palette(app.rel, app.settings.defaults.mood, app.settings.defaults.black_background);
	if (app.ui.main != NULL) RedrawWindow(app.ui.main, NULL, NULL, RDW_ALLCHILDREN | RDW_INVALIDATE | RDW_ERASE);
}

static void iw_walker_black_changed(void* ctx)
{
	(void)ctx;
	iw_style_set_palette(app.rel, app.settings.defaults.mood, app.settings.defaults.black_background);
	if (app.ui.main != NULL)
	{
		/* The black skin is the frame's own: a frame change repaints the caption and the borders. */
		SetWindowPos(app.ui.main, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
		RedrawWindow(app.ui.main, NULL, NULL, RDW_ALLCHILDREN | RDW_INVALIDATE | RDW_FRAME | RDW_ERASE);
	}
}

static void iw_walker_mood_changed(void* ctx, int32_t pos)
{
	(void)ctx;
	app.settings.defaults.mood = pos;
	iw_walker_repaint_palette();
}

/* FrameImageWalker::SetPosition: the help takes the top, and the mood and the tip share the row under it. */
static void iw_walker_layout(iw_layer* layer, RECT in)
{
	RECT r = in;
	RECT row;
	RECT mood;
	RECT tip;
	int32_t middle;

	InflateRect(&r, -IW_WALKER_MARGIN_X, -IW_WALKER_MARGIN_Y);
	layer->rect = r;
	iw_layer_layout(&iw_walker.help.base, r);

	row = r;
	row.top = iw_walker.help.base.rect.bottom;
	InflateRect(&row, -IW_WALKER_MARGIN_X, -IW_WALKER_MARGIN_Y);
	middle = (row.left + row.right) / 2;
	mood = row;
	tip = row;
	mood.right = middle;
	tip.left = middle;
	iw_layer_layout(&iw_walker.mood.base, mood);
	iw_layer_layout(&iw_walker.tip.base, tip);
	layer->rect.bottom = iw_walker.mood.base.rect.bottom > iw_walker.tip.base.rect.bottom
	                         ? iw_walker.mood.base.rect.bottom
	                         : iw_walker.tip.base.rect.bottom;
}

static const iw_layer_ops iw_walker_ops = {iw_walker_layout, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL};

void iw_walker_init(void)
{
	static const int32_t tip_ids[IW_WALKER_TIP_COUNT] = {IDS_TIP1, IDS_TIP2, IDS_TIP3, IDS_TIP4, IDS_TIP5, IDS_TIP6};
	wchar_t text[IW_WALKER_TEXT_CHARS];
	size_t length;
	int32_t index;

	memset(&iw_walker, 0, sizeof iw_walker);
	iw_layer_init(&iw_walker.base, &iw_walker_ops, false, false);
	iw_arena_init_growable(&iw_walker.text, 0);

	iw_group_init(&iw_walker.help, IW_WSTR("ImageWalker"), true);
	iw_group_init(&iw_walker.mood, IW_WSTR("Mood"), true);
	iw_group_init(&iw_walker.tip, IW_WSTR("Tip"), true);

	length = LoadStringW(app.ui.instance, IDS_START_FREE, text, IW_WALKER_TEXT_CHARS);
	iw_text_layer_init(&iw_walker.start, iw_arena_wstring(&iw_walker.text, iw_wstring_make(text, length)),
	                   IW_FONT_STANDARD, IW_TEXT_NORMAL, 0);
	iw_bullet_init(&iw_walker.bullet, IW_WSTR("Click here for help"), IW_WALKER_HELP_GLYPH, ID_HELP_FINDER);

	/* The tip is picked once, from the tick count, as the legacy's FrameTip does when it is constructed. */
	srand(GetTickCount());
	index = (int32_t)(rand() % IW_WALKER_TIP_COUNT);
	length = LoadStringW(app.ui.instance, (UINT)tip_ids[index], text, IW_WALKER_TEXT_CHARS);
	iw_text_layer_init(&iw_walker.tip_text, iw_arena_wstring(&iw_walker.text, iw_wstring_make(text, length)),
	                   IW_FONT_STANDARD, IW_TEXT_NORMAL, 0);

	iw_slider_init(&iw_walker.mood_slider, 0, 255, app.settings.defaults.mood, iw_walker_mood_changed, NULL);
	iw_check_box_init(&iw_walker.black_background, IW_WSTR("Black background"), &app.settings.defaults.black_background,
	                  iw_walker_black_changed, NULL);
	iw_check_box_init(&iw_walker.black_skin, IW_WSTR("Black skin"), &app.settings.defaults.black_skin, iw_walker_black_changed,
	                  NULL);

	iw_walker.help_items[0] = &iw_walker.start.base;
	iw_walker.help_items[1] = &iw_walker.bullet.base;
	iw_layer_set_children(&iw_walker.help.frames.base, iw_walker.help_items, 2);
	iw_walker.mood_items[0] = &iw_walker.mood_slider.base;
	iw_walker.mood_items[1] = &iw_walker.black_background.base;
	iw_walker.mood_items[2] = &iw_walker.black_skin.base;
	iw_layer_set_children(&iw_walker.mood.frames.base, iw_walker.mood_items, 3);
	iw_walker.tip_items[0] = &iw_walker.tip_text.base;
	iw_layer_set_children(&iw_walker.tip.frames.base, iw_walker.tip_items, 1);

	iw_walker.items[0] = &iw_walker.help.base;
	iw_walker.items[1] = &iw_walker.mood.base;
	iw_walker.items[2] = &iw_walker.tip.base;
	iw_layer_set_children(&iw_walker.base, iw_walker.items, 3);
}

void iw_walker_free(void)
{
	iw_group_free(&iw_walker.help);
	iw_group_free(&iw_walker.mood);
	iw_group_free(&iw_walker.tip);
	iw_arena_free(&iw_walker.text);
}

iw_layer* iw_walker_layer(void)
{
	return &iw_walker.base;
}
