/* ImageWalker 2.0, 2.2 and 2.3 in C: Select Tagged Images (ViewTagDlg.h, IDD_TAG) and the selection that follows it (ViewNormal.h's
   SelectTagFromDialog).

   The dialog asks for the tags and does not write anything else: OK saves the raw text in the settings (Settings\Tags), and
   Cancel or Escape stores nothing. The selection then uses the text without its leading and trailing white space, and when
   no image matches, the message "No images in this folder are tagged '%s'." explains why the selection was emptied. */

#include "iw_dlg.h"

#include "iw_app.h"
#include "iw_folder.h"
#include "iw_ui.h"

#include "resource.h"

#include <windows.h>

typedef struct iw_tag_dialog
{
	iw_arena* arena;
	iw_wstring initial; /* the settings' text, NUL terminated */
	iw_wstring result;  /* the text the user kept on OK, NUL terminated */
} iw_tag_dialog;

static INT_PTR CALLBACK iw_tag_proc(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
	iw_tag_dialog* state = (iw_tag_dialog*)GetWindowLongPtrW(dialog, DWLP_USER);

	switch (message)
	{
	case WM_INITDIALOG:
		state = (iw_tag_dialog*)lparam;
		SetWindowLongPtrW(dialog, DWLP_USER, (LONG_PTR)state);
		iw_dlg_center(dialog, GetWindow(dialog, GW_OWNER));
		iw_dlg_set_item_text(dialog, IDC_TAGS, state->initial);
		return TRUE;

	case WM_COMMAND:
		if (LOWORD(wparam) == IDOK && state != NULL)
		{
			state->result = iw_dlg_item_text(state->arena, dialog, IDC_TAGS);
			EndDialog(dialog, IDOK);
			return TRUE;
		}
		if (LOWORD(wparam) == IDCANCEL)
		{
			EndDialog(dialog, IDCANCEL);
			return TRUE;
		}
		return FALSE;
	}
	return FALSE;
}

/* White space as CString::Trim removes it: space, tab, line feed, vertical tab, form feed and carriage return. */
static bool iw_tag_is_space(wchar_t c)
{
	return c == L' ' || (c >= 0x09 && c <= 0x0D);
}

static iw_wstring iw_tag_trim(iw_wstring text)
{
	size_t first = 0;
	size_t last = text.len;
	while (first < last && iw_tag_is_space(text.p[first])) ++first;
	while (last > first && iw_tag_is_space(text.p[last - 1])) --last;
	return iw_wstring_sub(text, first, last - first);
}

void iw_dlg_tag_select(HWND owner)
{
	iw_arena a;
	iw_arena_init_growable(&a, 0);

	iw_tag_dialog state;
	memset(&state, 0, sizeof state);
	state.arena = &a;
	state.initial = iw_arena_wstring(&a, app.settings.tags);

	const INT_PTR answer = DialogBoxParamW(app.ui.instance, MAKEINTRESOURCEW(IDD_TAG), owner, iw_tag_proc,
	                                       (LPARAM)&state);
	if (answer == IDOK && state.result.p != NULL)
	{
		/* The raw text is kept as the user typed it, as the legacy's Settings\Tags is. */
		app.settings.tags = iw_arena_wstring(&app.settings.strings, state.result);

		const iw_wstring tag = iw_tag_trim(state.result);
		if (iw_folder_select_tag(&app.folder, tag) == 0)
		{
			const iw_wstring args[1] = {tag};
			const iw_wstring text = iw_dlg_format(&a, iw_dlg_string(&a, IDS_NO_MATCHING_TAG_FMT), args, 1);
			iw_ui_message(owner, text, IW_WSTR("ImageWalker"), MB_ICONHAND | MB_OK | MB_HELP);
		}
		iw_frame_update_select_status();
	}
	iw_arena_free(&a);
}
