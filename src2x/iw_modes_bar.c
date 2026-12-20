/* ImageWalker 2.2 in C: the mode column at the left of the window, with the favourites under it (iw_modes.h).

   The legacy CModeBar (ViewModeBar.h): a column 68 pixels wide (64 plus 4), with the seven mode buttons at the top, 64 by 64 and
   a 32-pixel glyph each, and the favourites beneath, one button per favourite, oldest first, with the shell's large icons. A
   mode button is checked when its command is checked, and a favourite posts ID_GOTO_FIRST plus its index. The column is hidden
   in full screen, where the frame hides its chrome. The shared resource IDB_MODE_BAR_BUTTONS is 2.2's; the other releases have no
   mode column, so their builds leave its glyphs out. */

#include "iw_modes.h"

#include "iw_app.h"
#include "iw_commands.h"
#include "iw_shell.h"

#include "resource.h"

#include <commctrl.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <windows.h>

#define IW_CLASS_MODE_BAR L"ImageWalkerModeBar"
/* The button size and the column width: kButtonSize and kWidth in ViewModeBar.h. */
#define IW_BAR_BUTTON 64
#define IW_BAR_WIDTH (IW_BAR_BUTTON + 4)
/* The glyph frames: 32 pixels each, ten of them in IDB_MODE_BAR_BUTTONS. */
#define IW_BAR_GLYPH 32
#define IW_BAR_MODES 7

#ifdef IDB_MODE_BAR_BUTTONS
#define IW_BAR_GLYPHS_BITMAP IDB_MODE_BAR_BUTTONS
#endif

typedef struct iw_bar_mode
{
	uint32_t command;
	int32_t glyph;
} iw_bar_mode;

/* The modes in their order, with the glyph frame each one uses (ViewModeBar.h's s_modes). */
static const iw_bar_mode iw_bar_modes[IW_BAR_MODES] = {
	{ID_VIEW_NORMAL, 8}, {ID_VIEW_FOLDERS, 0}, {ID_VIEW_SEARCHADVANCED, 4},  {ID_VIEW_DESCRIPTION, 3},
	{ID_VIEW_EDIT, 5},   {ID_VIEW_PRINT, 7},   {ID_VIEW_IMAGEFULLSCREEN, 1},
};

static struct
{
	HWND container;
	HWND modes;
	HWND places;
	bool registered;
	HIMAGELIST glyphs;
} bar = {0};

static bool iw_modes_bar_is_mode(uint32_t command)
{
	for (int i = 0; i < IW_BAR_MODES; ++i)
	{
		if (iw_bar_modes[i].command == command) return true;
	}
	return false;
}

/* The place of the two toolbars inside the column: the modes at the top, at the height their buttons need, and the favourites
   beneath, which take the rest (Layout in ViewModeBar.h). */
static void iw_modes_bar_place_children(void)
{
	if (bar.container == NULL) return;
	RECT client;
	GetClientRect(bar.container, &client);
	const int32_t width = client.right - client.left;
	const int32_t height = client.bottom - client.top;
	int32_t modes_height = 0;
	if (bar.modes != NULL)
	{
		const int32_t buttons = (int32_t)SendMessageW(bar.modes, TB_BUTTONCOUNT, 0, 0);
		const DWORD size = (DWORD)SendMessageW(bar.modes, TB_GETBUTTONSIZE, 0, 0);
		const int32_t button_height = HIWORD(size) > 0 ? (int32_t)HIWORD(size) : IW_BAR_BUTTON;
		modes_height = button_height * buttons;
		if (modes_height > height) modes_height = height;
		SetWindowPos(bar.modes, NULL, 0, 0, width, modes_height, SWP_NOZORDER | SWP_NOACTIVATE);
	}
	if (bar.places != NULL)
	{
		const int32_t rest = height - modes_height > 0 ? height - modes_height : 0;
		SetWindowPos(bar.places, NULL, 0, modes_height, width, rest, SWP_NOZORDER | SWP_NOACTIVATE);
	}
}

static void iw_modes_bar_paint_background(HWND window, HDC dc)
{
	RECT client;
	GetClientRect(window, &client);
	FillRect(dc, &client, GetSysColorBrush(COLOR_BTNFACE));
}

static LRESULT CALLBACK iw_modes_bar_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_SIZE: iw_modes_bar_place_children(); return 0;

	case WM_ERASEBKGND:
		iw_modes_bar_paint_background(window, (HDC)wparam);
		return 1;

	case WM_PRINTCLIENT:
		if (wparam != 0) iw_modes_bar_paint_background(window, (HDC)wparam);
		return 0;

	case WM_DESTROY:
		/* The shell's image list is shared and must not be destroyed with the toolbar. */
		if (bar.places != NULL) SendMessageW(bar.places, TB_SETIMAGELIST, 0, 0);
		if (bar.glyphs != NULL)
		{
			ImageList_Destroy(bar.glyphs);
			bar.glyphs = NULL;
		}
		bar.modes = NULL;
		bar.places = NULL;
		bar.container = NULL;
		return 0;

	case WM_COMMAND:
	case WM_NOTIFY:
		/* The toolbars' commands and notifications belong to the frame, which routes them like the other windows'. */
		return SendMessageW(GetParent(window), message, wparam, lparam);

	default: break;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

static bool iw_modes_bar_register(void)
{
	if (bar.registered) return true;
	WNDCLASSEXW wc;
	memset(&wc, 0, sizeof wc);
	wc.cbSize = sizeof wc;
	wc.style = CS_HREDRAW | CS_VREDRAW;
	wc.lpfnWndProc = iw_modes_bar_proc;
	wc.hInstance = app.ui.instance;
	wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
	wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
	wc.lpszClassName = IW_CLASS_MODE_BAR;
	if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
	bar.registered = true;
	return true;
}

/* CreateBar: a toolbar with the legacy's styles and 64 by 64 buttons, under the column. */
static HWND iw_modes_bar_create_toolbar(HWND parent, int32_t id)
{
	const HWND toolbar = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL,
	                                     WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | CCS_LEFT |
	                                         CCS_NODIVIDER | CCS_NORESIZE | CCS_NOPARENTALIGN | TBSTYLE_TRANSPARENT |
	                                         TBSTYLE_TOOLTIPS | TBSTYLE_WRAPABLE | TBSTYLE_FLAT,
	                                     0, 0, 0, 0, parent, (HMENU)(INT_PTR)id, app.ui.instance, NULL);
	if (toolbar == NULL) return NULL;
	SendMessageW(toolbar, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
	SendMessageW(toolbar, TB_SETBUTTONSIZE, 0, MAKELONG(IW_BAR_BUTTON, IW_BAR_BUTTON));
	SendMessageW(toolbar, TB_SETBUTTONWIDTH, 0, MAKELONG(IW_BAR_BUTTON, IW_BAR_BUTTON));
	return toolbar;
}

/* The caption of a command: its string-table entry up to the newline (the legacy's LoadString then Find('\n')). */
static size_t iw_modes_bar_caption(uint32_t command, wchar_t* out, size_t capacity)
{
	const int n = LoadStringW(app.ui.instance, command, out, (int)capacity);
	size_t length = n > 0 ? (size_t)n : 0;
	for (size_t i = 0; i < length; ++i)
	{
		if (out[i] == L'\n')
		{
			length = i;
			break;
		}
	}
	out[length] = L'\0';
	return length;
}

/* The mode buttons: checked when their command is checked, greyed when it is not enabled. */
static void iw_modes_bar_apply_state(uint32_t id, bool enabled, bool checked)
{
	if (bar.modes == NULL || !iw_modes_bar_is_mode(id)) return;
	SendMessageW(bar.modes, TB_ENABLEBUTTON, id, MAKELPARAM(enabled ? TRUE : FALSE, 0));
	SendMessageW(bar.modes, TB_CHECKBUTTON, id, MAKELPARAM(checked ? TRUE : FALSE, 0));
}

/* The favourites, one button each: the shell's icon and the folder's name, with ID_GOTO_FIRST plus the index. The list is the
   user's, in the order it was kept. */
static void iw_modes_bar_fill_places(void)
{
	if (bar.places == NULL) return;
	while (SendMessageW(bar.places, TB_BUTTONCOUNT, 0, 0) > 0)
	{
		SendMessageW(bar.places, TB_DELETEBUTTON, 0, 0);
	}
	iw_arena scratch;
	iw_arena_init_growable(&scratch, 0);
	const size_t count = app.settings.favourites.count;
	for (size_t i = 0; i < count && i < IW_FAVOURITE_MAX; ++i)
	{
		LPITEMIDLIST pidl = NULL;
		const iw_wstring path = app.settings.favourites.p[i];
		if (iw_shell_pidl_from_path(&scratch, path, &pidl) != IW_OK || pidl == NULL) continue;
		const iw_wstring name = iw_shell_pidl_name(&scratch, pidl);
		wchar_t text[MAX_PATH + 2];
		const size_t length = name.len < MAX_PATH ? name.len : MAX_PATH;
		if (length > 0) memcpy(text, name.p, length * sizeof(wchar_t));
		text[length] = L'\0';
		text[length + 1] = L'\0';
		const int32_t icon = iw_shell_pidl_icon(pidl, false);
		const INT_PTR string = SendMessageW(bar.places, TB_ADDSTRINGW, 0, (LPARAM)text);
		TBBUTTON button;
		memset(&button, 0, sizeof button);
		button.iBitmap = icon;
		button.idCommand = IW_GOTO_FIRST + (uint32_t)i;
		button.fsState = TBSTATE_ENABLED;
		button.fsStyle = BTNS_BUTTON;
		button.iString = (INT_PTR)string;
		SendMessageW(bar.places, TB_ADDBUTTONSW, 1, (LPARAM)&button);
		iw_pidl_free(pidl);
	}
	iw_arena_free(&scratch);
	iw_modes_bar_place_children();
	if (bar.container != NULL) InvalidateRect(bar.container, NULL, TRUE);
}

static void iw_modes_bar_favourites_changed(void)
{
	iw_modes_bar_fill_places();
}

/* The column's layout: 68 pixels at the left of the client area below the chrome rows, nothing in full screen. */
static void iw_modes_bar_layout(RECT* client)
{
	if (bar.container == NULL) return;
	if (app.ui.full_screen)
	{
		ShowWindow(bar.container, SW_HIDE);
		return;
	}
	const int32_t height = client->bottom - client->top;
	SetWindowPos(bar.container, NULL, client->left, client->top, IW_BAR_WIDTH, height > 0 ? height : 0,
	             SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
	client->left += IW_BAR_WIDTH;
	iw_modes_bar_place_children();
}

static const iw_modes_hooks iw_modes_bar_hooks = {
	.layout = iw_modes_bar_layout,
	.apply_state = iw_modes_bar_apply_state,
	.favourites_changed = iw_modes_bar_favourites_changed,
};

/* The release's mode_selector entry for 2.2: creates the column under the frame with the mode buttons, and registers its hooks. */
iw_status iw_modes_bar_attach(HWND frame)
{
	if (frame == NULL || !iw_modes_bar_register()) return IW_FAILED;
	bar.container = CreateWindowExW(0, IW_CLASS_MODE_BAR, NULL, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, 0, 0, 0, 0,
	                                frame, NULL, app.ui.instance, NULL);
	if (bar.container == NULL) return IW_FAILED;
	bar.modes = iw_modes_bar_create_toolbar(bar.container, 0);
	if (bar.modes == NULL) return IW_FAILED;
#ifdef IW_BAR_GLYPHS_BITMAP
	bar.glyphs = ImageList_LoadImageW(app.ui.instance, MAKEINTRESOURCEW(IW_BAR_GLYPHS_BITMAP), IW_BAR_GLYPH, 1,
	                                  RGB(255, 0, 255), IMAGE_BITMAP, LR_CREATEDIBSECTION);
	if (bar.glyphs != NULL) SendMessageW(bar.modes, TB_SETIMAGELIST, 0, (LPARAM)bar.glyphs);
#endif
	for (int i = 0; i < IW_BAR_MODES; ++i)
	{
		wchar_t caption[258];
		const size_t len = iw_modes_bar_caption(iw_bar_modes[i].command, caption, 256);
		caption[len + 1] = L'\0';
		const INT_PTR string = SendMessageW(bar.modes, TB_ADDSTRINGW, 0, (LPARAM)caption);
		TBBUTTON button;
		memset(&button, 0, sizeof button);
		button.iBitmap = iw_bar_modes[i].glyph;
		button.idCommand = iw_bar_modes[i].command;
		button.fsState = TBSTATE_ENABLED;
		button.fsStyle = BTNS_CHECK;
		button.iString = (INT_PTR)string;
		SendMessageW(bar.modes, TB_ADDBUTTONSW, 1, (LPARAM)&button);
	}
	iw_modes_register(&iw_modes_bar_hooks);
	iw_modes_bar_place_children();
	return IW_OK;
}

/* The release's favourites_bar entry for 2.2: the favourites' toolbar under the mode buttons. It needs the column, which the mode
   selector entry made before it. */
iw_status iw_modes_favourites_attach(HWND frame)
{
	(void)frame;
	if (bar.container == NULL) return IW_FAILED;
	bar.places = iw_modes_bar_create_toolbar(bar.container, (int32_t)IW_GOTO_FIRST);
	if (bar.places == NULL) return IW_FAILED;
	SendMessageW(bar.places, TB_SETIMAGELIST, 0, (LPARAM)iw_shell_image_list(true));
	iw_modes_bar_fill_places();
	iw_modes_bar_place_children();
	return IW_OK;
}
