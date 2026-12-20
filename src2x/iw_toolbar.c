/* ImageWalker 2.0, 2.2 and 2.3 in C: the three toolbars of the chrome (iw_toolbar.h).

   The layouts are the legacy's s_toolbarMain, s_toolbarEdit and s_toolbarPrint (AppCommands.cpp). The mode group opens each
   toolbar in 2.3 only; the entries of the other releases are the same without it. */

#include "iw_toolbar.h"

#include "iw_app.h"
#include "iw_commands.h"
#include "iw_style.h"

#include "resource.h"

#include <commctrl.h>
#include <limits.h>
#include <string.h>
#include <windows.h>

#define IW_TOOLBAR_BUTTON_SIZE 22
#define IW_TOOLBAR_CAPTION_CHARS 512
#define IW_TOOLBAR_STYLE                                                                                               \
	(WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | CCS_NODIVIDER | CCS_NORESIZE | CCS_NOPARENTALIGN |                 \
	 TBSTYLE_TOOLTIPS | TBSTYLE_LIST | TBSTYLE_FLAT | TBSTYLE_TRANSPARENT)

/* One entry of a layout: a command, or a separator when id is zero, for the releases the mask names. */
typedef struct iw_toolbar_entry
{
	uint32_t id;
	uint8_t releases;
} iw_toolbar_entry;

#define IW_TB(id, releases) {(id), (releases)}
#define IW_TB_SEP(releases) {0u, (releases)}
#define IW_TB_MODE_GROUP(releases)                                                                                     \
	IW_TB(ID_VIEW_FOLDERS, releases), IW_TB(ID_VIEW_SEARCHADVANCED, releases), IW_TB(ID_VIEW_EDIT, releases),          \
		IW_TB(ID_VIEW_PRINT, releases), IW_TB_SEP(releases)

static const iw_toolbar_entry iw_toolbar_main_entries[] = {
	IW_TB_MODE_GROUP(IW_RELEASES_23),
	IW_TB(ID_BROWSE_BACK, IW_RELEASES_ALL),
	IW_TB(ID_BROWSE_FORWARD, IW_RELEASES_ALL),
	IW_TB(ID_BROWSE_PARENT, IW_RELEASES_ALL),
	IW_TB_SEP(IW_RELEASES_ALL),
	IW_TB(ID_VIEW_DESCRIPTION, IW_RELEASES_ALL),
	IW_TB_SEP(IW_RELEASES_ALL),
	IW_TB(ID_EDIT_UNDO_IMAGE, IW_RELEASES_ALL),
	IW_TB(ID_EDIT_SAVE, IW_RELEASES_ALL),
	IW_TB_SEP(IW_RELEASES_ALL),
	IW_TB(ID_IMAGE_PREVIOUS, IW_RELEASES_ALL),
	IW_TB(ID_VIEW_IMAGEFULLSCREEN, IW_RELEASES_ALL),
	IW_TB(ID_IMAGE_NEXT, IW_RELEASES_ALL),
	IW_TB_SEP(IW_RELEASES_ALL),
	IW_TB(ID_EDIT_DELETE, IW_RELEASES_ALL),
	IW_TB(ID_VIEW_REFRESHX, IW_RELEASES_ALL),
	IW_TB_SEP(IW_RELEASES_ALL),
	IW_TB(ID_FILE_GOTO, IW_RELEASES_ALL),
	IW_TB(ID_FILE_COPYTO, IW_RELEASES_ALL),
	IW_TB(ID_FILE_MOVETO, IW_RELEASES_ALL),
	IW_TB_SEP(IW_RELEASES_ALL),
	IW_TB(ID_HELP_FINDER, IW_RELEASES_ALL),
};

static const iw_toolbar_entry iw_toolbar_edit_entries[] = {
	IW_TB_MODE_GROUP(IW_RELEASES_23),
	IW_TB(ID_EDIT_ROTATELEFT, IW_RELEASES_ALL),
	IW_TB(ID_EDIT_ROTATERIGHT, IW_RELEASES_ALL),
	IW_TB_SEP(IW_RELEASES_ALL),
	IW_TB(ID_EDIT_COMPARE, IW_RELEASES_ALL),
	IW_TB_SEP(IW_RELEASES_ALL),
	IW_TB(ID_EDIT_SAVE, IW_RELEASES_ALL),
	IW_TB(ID_EDIT_SAVEAS, IW_RELEASES_ALL),
	IW_TB(ID_EDIT_CANCEL_EDITS, IW_RELEASES_ALL),
	IW_TB_SEP(IW_RELEASES_ALL),
	IW_TB(ID_HELP_FINDER, IW_RELEASES_ALL),
};

static const iw_toolbar_entry iw_toolbar_print_entries[] = {
	IW_TB_MODE_GROUP(IW_RELEASES_23),
	IW_TB(ID_FILE_PRINT, IW_RELEASES_ALL),
	IW_TB(ID_FILE_PAGE_SETUP, IW_RELEASES_ALL),
	IW_TB_SEP(IW_RELEASES_ALL),
	IW_TB(ID_PP_BACK, IW_RELEASES_ALL),
	IW_TB(ID_PP_FORWARD, IW_RELEASES_ALL),
	IW_TB_SEP(IW_RELEASES_ALL),
	IW_TB(ID_FILE_PRINTING_SAVECONTACTSHEET, IW_RELEASES_ALL),
	IW_TB_SEP(IW_RELEASES_ALL),
	IW_TB(ID_HELP_FINDER, IW_RELEASES_ALL),
};

/* The layout of a toolbar for the running release. */
typedef struct iw_toolbar_layout
{
	const iw_toolbar_entry* entries;
	size_t count;
	uint32_t control_id;
} iw_toolbar_layout;

static iw_toolbar_layout iw_toolbar_layout_of(iw_toolbar_kind kind)
{
	iw_toolbar_layout layout = {NULL, 0, 0};
	switch (kind)
	{
	case IW_TOOLBAR_MAIN:
		layout.entries = iw_toolbar_main_entries;
		layout.count = sizeof iw_toolbar_main_entries / sizeof iw_toolbar_main_entries[0];
		layout.control_id = IDR_MAINFRAME;
		break;
	case IW_TOOLBAR_EDIT:
		layout.entries = iw_toolbar_edit_entries;
		layout.count = sizeof iw_toolbar_edit_entries / sizeof iw_toolbar_edit_entries[0];
		layout.control_id = IW_TOOLBAR_ID_EDIT;
		break;
	case IW_TOOLBAR_PRINT:
		layout.entries = iw_toolbar_print_entries;
		layout.count = sizeof iw_toolbar_print_entries / sizeof iw_toolbar_print_entries[0];
		layout.control_id = IW_TOOLBAR_ID_PRINT;
		break;
	default: IW_CHECK(false);
	}
	return layout;
}

static struct
{
	HIMAGELIST glyphs;
	HIMAGELIST scaled;
} iw_toolbar_state;

HIMAGELIST iw_toolbar_glyphs(void)
{
	if (iw_toolbar_state.glyphs == NULL)
	{
		HIMAGELIST images = ImageList_Create(16, 16, ILC_COLOR32, 0, 1);
		/* No ILC_MASK: an image added without a mask is opaque, so the alpha channel shows, as the legacy's did. */
		HBITMAP bitmap = (HBITMAP)LoadImageW(app.ui.instance, MAKEINTRESOURCEW(IDB_COMMAND_TOOLBAR_ALPHA), IMAGE_BITMAP,
		                                     0, 0, LR_DEFAULTSIZE | LR_CREATEDIBSECTION);
		if (images != NULL && bitmap != NULL) ImageList_Add(images, bitmap, NULL);
		if (bitmap != NULL) DeleteObject(bitmap);
		iw_toolbar_state.glyphs = images;
	}
	return iw_toolbar_state.glyphs;
}

void iw_toolbar_free(void)
{
	if (iw_toolbar_state.glyphs != NULL) ImageList_Destroy(iw_toolbar_state.glyphs);
	if (iw_toolbar_state.scaled != NULL) ImageList_Destroy(iw_toolbar_state.scaled);
	iw_toolbar_state.glyphs = NULL;
	iw_toolbar_state.scaled = NULL;
}

void iw_toolbar_set_dpi(void)
{
	const int32_t glyph = iw_ui_px(16);
	const int32_t size = iw_ui_px(IW_TOOLBAR_BUTTON_SIZE);
	HIMAGELIST scaled = NULL;
	if (glyph != 16)
	{
		scaled = iw_dpi_glyph_strip(app.ui.instance, IDB_COMMAND_TOOLBAR_ALPHA, 16, glyph, CLR_NONE);
		if (scaled == NULL) iw_log_warn(&app.log, IW_WSTR("Could not scale the toolbar glyphs"));
	}
	const HWND bars[] = {app.ui.toolbar_main, app.ui.toolbar_edit, app.ui.toolbar_print};
	for (size_t i = 0; i < sizeof bars / sizeof bars[0]; ++i)
	{
		SendMessageW(bars[i], TB_SETIMAGELIST, 0, (LPARAM)(scaled != NULL ? scaled : iw_toolbar_glyphs()));
		SendMessageW(bars[i], TB_SETBUTTONSIZE, 0, MAKELPARAM(size, size));
		SendMessageW(bars[i], TB_AUTOSIZE, 0, 0);
	}
	if (iw_toolbar_state.scaled != NULL) ImageList_Destroy(iw_toolbar_state.scaled);
	iw_toolbar_state.scaled = scaled;
}

/* The text of a command's string up to its first line feed (the caption) or from it on (the tool tip). A string with no
   line feed is both. */
static iw_wstring iw_toolbar_part(const wchar_t* text, size_t length, bool tooltip)
{
	iw_wstring out = {text, length};
	for (size_t i = 0; i < length; ++i)
	{
		if (text[i] != L'\n') continue;
		out.p = tooltip ? text + i + 1 : text;
		out.len = tooltip ? length - i - 1 : i;
		break;
	}
	return out;
}

static size_t iw_toolbar_load(uint32_t string_id, wchar_t* buffer, size_t capacity)
{
	const int n = LoadStringW(app.ui.instance, string_id, buffer, (int)capacity);
	return n > 0 ? (size_t)n : 0;
}

static HWND iw_toolbar_make(HWND parent, const iw_toolbar_layout* layout, iw_arena* scratch)
{
	const size_t slots = layout->count;
	TBBUTTON* buttons = (TBBUTTON*)iw_arena_alloc_uninit(scratch, slots * sizeof(TBBUTTON), sizeof(void*));
	wchar_t* captions = (wchar_t*)iw_arena_alloc_uninit(scratch,
	                                                    (slots * IW_TOOLBAR_CAPTION_CHARS + 2) * sizeof(wchar_t),
	                                                    sizeof(wchar_t));
	if (buttons == NULL || captions == NULL) return NULL;
	wchar_t text[IW_TOOLBAR_CAPTION_CHARS];

	const uint8_t current = iw_releases_current();
	size_t count = 0;
	size_t caption_length = 0;
	size_t strings = 0;
	for (size_t i = 0; i < layout->count; ++i)
	{
		const iw_toolbar_entry* entry = &layout->entries[i];
		if ((entry->releases & current) == 0) continue;

		TBBUTTON* button = &buttons[count];
		memset(button, 0, sizeof *button);
		button->iString = -1;
		if (entry->id == 0)
		{
			button->fsStyle = BTNS_SEP;
			++count;
			continue;
		}

		const iw_command* row = iw_command_find(entry->id);
		if (row == NULL) continue; /* an ID without a command row is dropped, as the legacy did */

		button->iBitmap = row->image;
		button->idCommand = (int)row->id;
		button->fsState = TBSTATE_ENABLED;
		button->fsStyle = (BYTE)(row->style | BTNS_AUTOSIZE);
		if (row->string_id != -1)
		{
			const size_t n = iw_toolbar_load((uint32_t)row->string_id, text, IW_TOOLBAR_CAPTION_CHARS);
			const iw_wstring caption = iw_toolbar_part(text, n, false);
			memcpy(captions + caption_length, caption.p, caption.len * sizeof(wchar_t));
			caption_length += caption.len;
			captions[caption_length++] = L'\0';
			button->iString = (INT_PTR)strings++;
		}
		++count;
	}
	captions[caption_length] = L'\0';

	HWND toolbar = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL, IW_TOOLBAR_STYLE, 0, 0, 0, 0, parent,
	                               (HMENU)(UINT_PTR)layout->control_id, app.ui.instance, NULL);
	if (toolbar == NULL) return NULL;

	/* AddStrings takes the captions as NUL-terminated strings, with an empty one after the last. */
	if (strings > 0) SendMessageW(toolbar, TB_ADDSTRINGW, 0, (LPARAM)captions);
	SendMessageW(toolbar, TB_SETEXTENDEDSTYLE, 0, TBSTYLE_EX_DRAWDDARROWS);
	SendMessageW(toolbar, WM_SETFONT, (WPARAM)iw_style_font(IW_FONT_STANDARD), MAKELPARAM(TRUE, 0));
	SendMessageW(toolbar, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
	SendMessageW(toolbar, TB_SETIMAGELIST, 0, (LPARAM)iw_toolbar_glyphs());
	SendMessageW(toolbar, TB_SETBUTTONSIZE, 0, MAKELPARAM(IW_TOOLBAR_BUTTON_SIZE, IW_TOOLBAR_BUTTON_SIZE));
	SendMessageW(toolbar, TB_ADDBUTTONSW, (WPARAM)count, (LPARAM)buttons);
	SendMessageW(toolbar, TB_AUTOSIZE, 0, 0);

	/* The legacy's tool tips: 2000 ms to appear, never auto-hidden, shown again at once, 400 pixels wide. */
	HWND tips = (HWND)SendMessageW(toolbar, TB_GETTOOLTIPS, 0, 0);
	if (tips != NULL)
	{
		SendMessageW(tips, TTM_SETDELAYTIME, TTDT_INITIAL, MAKELPARAM(2000, 0));
		SendMessageW(tips, TTM_SETDELAYTIME, TTDT_AUTOPOP, MAKELPARAM(SHRT_MAX, 0));
		SendMessageW(tips, TTM_SETDELAYTIME, TTDT_RESHOW, MAKELPARAM(0, 0));
		SendMessageW(tips, TTM_SETMAXTIPWIDTH, 0, 400);
	}
	return toolbar;
}

bool iw_toolbar_create(HWND parent, HWND out[IW_TOOLBAR_COUNT])
{
	iw_arena scratch;
	iw_arena_init_growable(&scratch, 0);
	bool ok = true;
	for (int kind = 0; kind < IW_TOOLBAR_COUNT; ++kind)
	{
		const iw_toolbar_layout layout = iw_toolbar_layout_of((iw_toolbar_kind)kind);
		const iw_arena_mark mark = iw_arena_save(&scratch);
		out[kind] = iw_toolbar_make(parent, &layout, &scratch);
		iw_arena_restore(&scratch, mark);
		if (out[kind] == NULL)
		{
			iw_log_error(&app.log, IW_WSTR("Failed to create a toolbar"));
			ok = false;
			break;
		}
	}
	iw_arena_free(&scratch);
	return ok;
}

size_t iw_toolbar_button_count(iw_toolbar_kind kind)
{
	const iw_toolbar_layout layout = iw_toolbar_layout_of(kind);
	const uint8_t current = iw_releases_current();
	size_t count = 0;
	for (size_t i = 0; i < layout.count; ++i)
	{
		const iw_toolbar_entry* entry = &layout.entries[i];
		if ((entry->releases & current) == 0) continue;
		if (entry->id == 0 || iw_command_find(entry->id) != NULL) ++count;
	}
	return count;
}

void iw_toolbar_apply_state(uint32_t id, bool enabled, bool checked)
{
	const HWND toolbars[IW_TOOLBAR_COUNT] = {app.ui.toolbar_main, app.ui.toolbar_edit, app.ui.toolbar_print};
	for (int i = 0; i < IW_TOOLBAR_COUNT; ++i)
	{
		if (toolbars[i] == NULL) continue;
		SendMessageW(toolbars[i], TB_ENABLEBUTTON, id, MAKELPARAM(enabled ? TRUE : FALSE, 0));
		SendMessageW(toolbars[i], TB_CHECKBUTTON, id, MAKELPARAM(checked ? TRUE : FALSE, 0));
	}
}

bool iw_toolbar_notify(const NMHDR* header)
{
	if (header->code != TBN_GETINFOTIPW) return false;
	NMTBGETINFOTIPW* tip = (NMTBGETINFOTIPW*)header;
	if (tip->pszText == NULL || tip->cchTextMax <= 0) return true;
	tip->pszText[0] = L'\0';
	const iw_command* row = iw_command_find((uint32_t)tip->iItem);
	if (row == NULL || row->string_id == -1) return true;

	wchar_t text[IW_TOOLBAR_CAPTION_CHARS];
	const size_t n = iw_toolbar_load((uint32_t)row->string_id, text, IW_TOOLBAR_CAPTION_CHARS);
	const iw_wstring part = iw_toolbar_part(text, n, true);
	const size_t room = (size_t)tip->cchTextMax - 1;
	const size_t copy = part.len < room ? part.len : room;
	memcpy(tip->pszText, part.p, copy * sizeof(wchar_t));
	tip->pszText[copy] = L'\0';
	return true;
}
