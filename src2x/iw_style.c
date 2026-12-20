/* ImageWalker 2.0, 2.2 and 2.3 in C: colours, fonts, cursors, icons, pens and brushes, and text measurement. The contract is
   iw_style.h. The rules are the legacy ViewRender.cpp of 2.0 (SetPalette) and 2.3 (SetMood, MoodPalette, the fonts and the
   text styles) and Imaging.h's Emphasize and Average, ported one for one. */

#include "iw_style.h"

#include "iw_dpi.h"
#include "resource.h"

#include <math.h>
#include <string.h>

#define IW_STYLE_PI 3.14159265358979323846
#define IW_STYLE_MOOD_COLOURS 256
#define IW_STYLE_PEN_SLOTS 64
#define IW_STYLE_BRUSH_SLOTS 256

typedef struct iw_style_pen_entry
{
	COLORREF colour;
	int width;
	HPEN pen;
} iw_style_pen_entry;

typedef struct iw_style_brush_entry
{
	COLORREF colour;
	HBRUSH brush;
} iw_style_brush_entry;

static iw_colours colours;
static HFONT fonts[IW_FONT_COUNT];
static UINT font_dpi;
static HCURSOR cursors[IW_CURSOR_COUNT];
static HICON icons[IW_ICON_COUNT];
static iw_style_pen_entry pens[IW_STYLE_PEN_SLOTS];
static size_t pen_count;
static iw_style_brush_entry brushes[IW_STYLE_BRUSH_SLOTS];
static size_t brush_count;

/* ---- Colours -------------------------------------------------------------------------------------------------------- */

static int32_t clamp_byte(int32_t value)
{
	return value < 0 ? 0 : (value > 255 ? 255 : value);
}

/* RGBA of Imaging.h: the channels saturated to a byte and packed as a COLORREF, alpha in the top byte. */
static COLORREF pack_rgba(int32_t r, int32_t g, int32_t b, int32_t a)
{
	return (COLORREF)clamp_byte(r) | ((COLORREF)clamp_byte(g) << 8) | ((COLORREF)clamp_byte(b) << 16) |
	       ((COLORREF)clamp_byte(a) << 24);
}

static int32_t red(COLORREF c)
{
	return (int32_t)(c & 0xFF);
}

static int32_t green(COLORREF c)
{
	return (int32_t)((c >> 8) & 0xFF);
}

static int32_t blue(COLORREF c)
{
	return (int32_t)((c >> 16) & 0xFF);
}

static int32_t alpha(COLORREF c)
{
	return (int32_t)((c >> 24) & 0xFF);
}

COLORREF iw_style_emphasize(COLORREF colour, int amount)
{
	const bool light = (red(colour) + green(colour) + blue(colour)) > (0x80 * 3);
	const int32_t n = light ? -amount : amount;
	return pack_rgba(red(colour) + n, green(colour) + n, blue(colour) + n, alpha(colour));
}

COLORREF iw_style_average(COLORREF a, COLORREF b)
{
	return pack_rgba((red(a) + red(b)) / 2, (green(a) + green(b)) / 2, (blue(a) + blue(b)) / 2,
	                 (alpha(a) + alpha(b)) / 2);
}

/* MoodPalette::GetLuminance: one channel of the ramp, a cosine from 160 down to 32 and back. */
static int32_t mood_luminance(int32_t i)
{
	return (int32_t)((64.0 * cos(i * IW_STYLE_PI / 128.0)) + 96.0);
}

/* MoodPalette::MoodToColor: the colour at a mood's low byte; mood 0 is the dark grey 0x303030. The three channels are the
   ramp at the mood, a third of the ramp on, and two thirds on. */
static COLORREF mood_colour(int32_t mood)
{
	const int32_t index = mood & 0xFF;
	if (index == 0) return 0x303030;
	const int32_t offset = IW_STYLE_MOOD_COLOURS / 3;
	return pack_rgba(mood_luminance(index), mood_luminance(index + offset), mood_luminance(index + 2 * offset), 0);
}

static void flush_pens_and_brushes(void)
{
	for (size_t i = 0; i < pen_count; ++i) DeleteObject(pens[i].pen);
	pen_count = 0;
	for (size_t i = 0; i < brush_count; ++i) DeleteObject(brushes[i].brush);
	brush_count = 0;
}

/* SetPalette of 2.0 and 2.2: the system colours, with the task pane on the face colour. */
static void set_system_palette(void)
{
	colours.window = GetSysColor(COLOR_WINDOW);
	colours.window_text = GetSysColor(COLOR_WINDOWTEXT);
	colours.highlight_text = GetSysColor(COLOR_HIGHLIGHTTEXT);
	colours.highlight = GetSysColor(COLOR_HIGHLIGHT);
	colours.task_text = GetSysColor(COLOR_WINDOWTEXT);
	colours.task_text_bold = GetSysColor(COLOR_WINDOWTEXT);
	colours.task_background = GetSysColor(COLOR_3DFACE);
	colours.task_frame = GetSysColor(COLOR_3DSHADOW);
	colours.menu_background = GetSysColor(COLOR_MENU);
	colours.face = GetSysColor(COLOR_3DFACE);
	colours.shadow = GetSysColor(COLOR_3DDKSHADOW);
	colours.light = GetSysColor(COLOR_3DLIGHT);
}

/* SetMood of 2.3: the Mood ramp for the task pane, the dark scheme with the black background, and the orange selection. */
static void set_mood_palette(int32_t mood, bool black_background)
{
	colours.task_text = 0x00FFFFFF;
	colours.task_text_bold = 0x00E0E0E0;
	colours.task_background = mood_colour(mood);
	colours.task_frame = 0x00A0A0A0;
	if (black_background)
	{
		colours.window = 0x00081018;
		colours.window_text = 0x00E0E0E0;
		colours.highlight_text = 0x00FFFFFF;
		colours.highlight = 0x001166CC;
	}
	else
	{
		colours.window = iw_style_emphasize(GetSysColor(COLOR_WINDOW), 32);
		colours.window_text = GetSysColor(COLOR_WINDOWTEXT);
		colours.highlight_text = GetSysColor(COLOR_HIGHLIGHTTEXT);
		colours.highlight = GetSysColor(COLOR_HIGHLIGHT);
	}
	colours.menu_background = iw_style_average(colours.window, 0x808080);
	colours.face = GetSysColor(COLOR_3DFACE);
	colours.shadow = GetSysColor(COLOR_3DDKSHADOW);
	colours.light = GetSysColor(COLOR_3DLIGHT);
}

void iw_style_set_palette(const iw_release* release, int32_t mood, bool black_background)
{
	if (release->palette == IW_PALETTE_MOOD) set_mood_palette(mood, black_background);
	else set_system_palette();
	flush_pens_and_brushes();
}

const iw_colours* iw_style_colours(void)
{
	return &colours;
}

/* ---- Fonts ---------------------------------------------------------------------------------------------------------- */

/* PopulateLogFont: the message font, with the ClearType quality, changed for each role. */
static HFONT make_font(iw_font font)
{
	LOGFONTW lf = iw_dpi_logfont(font_dpi, SPI_GETNONCLIENTMETRICS);
	lf.lfQuality = CLEARTYPE_QUALITY;

	switch (font)
	{
	case IW_FONT_SMALL: lf.lfHeight += iw_dpi_scale(4, font_dpi); break;
	case IW_FONT_HEADING:
		lf.lfHeight -= iw_dpi_scale(4, font_dpi);
		lf.lfWeight = FW_BOLD;
		break;
	case IW_FONT_BIG:
		lf.lfHeight -= iw_dpi_scale(8, font_dpi);
		lf.lfWeight = FW_BOLD;
		break;
	case IW_FONT_BIG_HOVER:
		lf.lfHeight -= iw_dpi_scale(8, font_dpi);
		lf.lfWeight = FW_EXTRABOLD;
		lf.lfUnderline = 1;
		break;
	case IW_FONT_LINK_HOVER: lf.lfUnderline = 1; break;
	case IW_FONT_HUGE:
		lf.lfHeight = iw_dpi_scale(-72, font_dpi);
		lf.lfWeight = FW_HEAVY;
		lf.lfEscapement = 33 * 10;
		break;
	default: break;
	}
	return CreateFontIndirectW(&lf);
}

HFONT iw_style_font(iw_font font)
{
	IW_CHECK((int)font >= 0 && font < IW_FONT_COUNT);
	if (fonts[font] == NULL) fonts[font] = make_font(font);
	return fonts[font];
}

static BOOL CALLBACK replace_font(HWND window, LPARAM param)
{
	const HFONT* old = (const HFONT*)param;
	const HFONT current = (HFONT)SendMessageW(window, WM_GETFONT, 0, 0);
	if (current != NULL)
	{
		for (int i = 0; i < IW_FONT_COUNT; ++i)
			if (current == old[i])
			{
				SendMessageW(window, WM_SETFONT, (WPARAM)fonts[i], TRUE);
				break;
			}
	}
	return TRUE;
}

void iw_style_set_dpi(HWND frame, UINT dpi)
{
	if (font_dpi == dpi) return;
	font_dpi = dpi;
	HFONT old[IW_FONT_COUNT] = {0};
	for (int i = 0; i < IW_FONT_COUNT; ++i)
	{
		if (fonts[i] == NULL) continue;
		HFONT scaled = make_font((iw_font)i);
		if (scaled == NULL) continue;
		old[i] = fonts[i];
		fonts[i] = scaled;
	}
	EnumChildWindows(frame, replace_font, (LPARAM)old);
	for (int i = 0; i < IW_FONT_COUNT; ++i)
		if (old[i] != NULL) DeleteObject(old[i]);
}

/* ---- Text ----------------------------------------------------------------------------------------------------------- */

DWORD iw_style_text_flags(iw_text_style style)
{
	switch (style)
	{
	case IW_TEXT_THUMBNAIL: return DT_NOPREFIX | DT_EDITCONTROL | DT_WORD_ELLIPSIS | DT_CENTER;
	case IW_TEXT_SELECTED_THUMBNAIL: return DT_NOPREFIX | DT_EDITCONTROL | DT_WORDBREAK | DT_CENTER;
	case IW_TEXT_ELLIPSIS: return DT_NOPREFIX | DT_EDITCONTROL | DT_WORD_ELLIPSIS;
	case IW_TEXT_ELLIPSIS_RIGHT: return DT_NOPREFIX | DT_EDITCONTROL | DT_WORD_ELLIPSIS | DT_RIGHT;
	case IW_TEXT_NORMAL_CENTRE: return DT_NOPREFIX | DT_EDITCONTROL | DT_WORDBREAK | DT_CENTER;
	case IW_TEXT_NORMAL_RIGHT: return DT_NOPREFIX | DT_EDITCONTROL | DT_WORDBREAK | DT_RIGHT;
	case IW_TEXT_SINGLE_LINE: return DT_SINGLELINE;
	case IW_TEXT_SINGLE_LINE_RIGHT: return DT_SINGLELINE | DT_RIGHT;
	case IW_TEXT_CENTER_IN_RECT: return DT_SINGLELINE | DT_CENTER | DT_VCENTER;
	case IW_TEXT_PROPERTY: return DT_WORDBREAK | DT_RIGHT;
	case IW_TEXT_TITLE: return DT_SINGLELINE | DT_WORD_ELLIPSIS;
	case IW_TEXT_NORMAL:
	default: return DT_NOPREFIX | DT_EDITCONTROL | DT_WORDBREAK;
	}
}

RECT iw_style_measure(iw_font font, iw_text_style style, iw_wstring text, RECT in)
{
	/* The DC is reused, but a DPI change must be free to replace the font. */
	static HDC measure_dc = NULL;
	if (measure_dc == NULL) measure_dc = CreateCompatibleDC(NULL);
	if (measure_dc == NULL) return in;

	HGDIOBJ old = SelectObject(measure_dc, iw_style_font(font));
	RECT rect = in;
	/* An empty text is measured as the legacy measured an empty string: NUL terminated, one line high. */
	const wchar_t* chars = text.len == 0 ? L"" : text.p;
	const int count = text.len == 0 ? -1 : (int)text.len;
	DrawTextW(measure_dc, chars, count, &rect, iw_style_text_flags(style) | DT_CALCRECT);
	if (old != NULL) SelectObject(measure_dc, old);
	return rect;
}

int32_t iw_style_text_extent(void)
{
	const RECT in = {0, 0, 100, 100};
	const RECT out = iw_style_measure(IW_FONT_STANDARD, IW_TEXT_THUMBNAIL, IW_WSTR("X"), in);
	return out.bottom - out.top;
}

/* ---- Cursors and icons ---------------------------------------------------------------------------------------------- */

static HCURSOR load_cursor(iw_cursor_kind kind)
{
	const HINSTANCE module = GetModuleHandleW(NULL);
	switch (kind)
	{
	case IW_CURSOR_LINK: return LoadCursorW(module, MAKEINTRESOURCEW(IDC_LINK));
	case IW_CURSOR_SELECT: return LoadCursorW(module, MAKEINTRESOURCEW(IDC_SELECT));
	case IW_CURSOR_MOVE: return LoadCursorW(module, MAKEINTRESOURCEW(IDC_MOVE));
	case IW_CURSOR_LEFT_RIGHT: return LoadCursorW(NULL, IDC_SIZEWE);
	case IW_CURSOR_HAND_UP: return LoadCursorW(module, MAKEINTRESOURCEW(IDC_HAND_UP));
	case IW_CURSOR_HAND_DOWN: return LoadCursorW(module, MAKEINTRESOURCEW(IDC_HAND_DOWN));
	case IW_CURSOR_INSERT: return LoadCursorW(module, MAKEINTRESOURCEW(IDC_INSERT));
	case IW_CURSOR_NORMAL:
	case IW_CURSOR_COUNT:
	default: return LoadCursorW(NULL, IDC_ARROW);
	}
}

HCURSOR iw_style_cursor(iw_cursor_kind kind)
{
	IW_CHECK((int)kind >= 0 && kind < IW_CURSOR_COUNT);
	if (cursors[kind] == NULL) cursors[kind] = load_cursor(kind);
	return cursors[kind];
}

static HICON load_icon(iw_icon_kind kind)
{
	const HINSTANCE module = GetModuleHandleW(NULL);
	switch (kind)
	{
	case IW_ICON_FOLDER: return LoadIconW(module, MAKEINTRESOURCEW(IDI_FOLDER));
	case IW_ICON_DEFAULT_FILE: return LoadIconW(module, MAKEINTRESOURCEW(IDI_DEFAULT_FILE));
	case IW_ICON_IMAGEWALKER:
	case IW_ICON_COUNT:
	default: return LoadIconW(module, MAKEINTRESOURCEW(IDI_IMAGEWALKER));
	}
}

HICON iw_style_icon(iw_icon_kind kind)
{
	IW_CHECK((int)kind >= 0 && kind < IW_ICON_COUNT);
	if (icons[kind] == NULL) icons[kind] = load_icon(kind);
	return icons[kind];
}

/* ---- Pens and brushes ----------------------------------------------------------------------------------------------- */

/* Past the cache's size a stock object is returned rather than an object that nothing would free. The cache is flushed on
   each palette change, so it holds one palette's colours, which are far fewer than its slots. */
HPEN iw_style_pen(COLORREF colour, int width)
{
	for (size_t i = 0; i < pen_count; ++i)
	{
		if (pens[i].colour == colour && pens[i].width == width) return pens[i].pen;
	}
	if (pen_count == IW_STYLE_PEN_SLOTS) return (HPEN)GetStockObject(BLACK_PEN);
	const HPEN pen = CreatePen(PS_SOLID, width, colour);
	if (pen == NULL) return (HPEN)GetStockObject(BLACK_PEN);
	pens[pen_count].colour = colour;
	pens[pen_count].width = width;
	pens[pen_count].pen = pen;
	++pen_count;
	return pen;
}

HBRUSH iw_style_brush(COLORREF colour)
{
	for (size_t i = 0; i < brush_count; ++i)
	{
		if (brushes[i].colour == colour) return brushes[i].brush;
	}
	if (brush_count == IW_STYLE_BRUSH_SLOTS) return (HBRUSH)GetStockObject(BLACK_BRUSH);
	const HBRUSH brush = CreateSolidBrush(colour);
	if (brush == NULL) return (HBRUSH)GetStockObject(BLACK_BRUSH);
	brushes[brush_count].colour = colour;
	brushes[brush_count].brush = brush;
	++brush_count;
	return brush;
}
