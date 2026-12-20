/* ImageWalker 2.0, 2.2 and 2.3 in C: the entry points of iw_ui.h that one window package calls in another.

   The message box every prompt uses, the title bar and the help. The completion post and the frame's calls are in
   iw_frame.c. */

#include "iw_app.h"
#include "iw_ui.h"

#include "resource.h"

#include <windows.h>

int iw_ui_message(HWND owner, iw_wstring text, iw_wstring caption, UINT type)
{
	iw_arena scratch;
	iw_arena_init_growable(&scratch, 0);
	const iw_wstring body = iw_arena_wstring(&scratch, text);
	const iw_wstring title = iw_arena_wstring(&scratch, caption.len > 0 ? caption : IW_WSTR("ImageWalker"));
	const int button = MessageBoxW(owner, body.p, title.p, type);
	iw_arena_free(&scratch);
	return button;
}

/* "<folder> - ImageWalker 2.3", with " Debug" after it in debug builds, as the legacy's UpdateTitle wrote it. */
void iw_ui_set_title(iw_wstring folder)
{
	if (app.ui.main == NULL) return;
	iw_arena scratch;
	iw_arena_init_growable(&scratch, 0);
	wchar_t release[128];
	const int n = LoadStringW(app.ui.instance, IDR_MAINFRAME, release, 128);
	const iw_wstring name = {release, n > 0 ? (size_t)n : 0};
	const iw_wstring separator = IW_WSTR(" - ");
#ifdef _DEBUG
	const iw_wstring debug = IW_WSTR(" Debug");
#else
	const iw_wstring debug = {NULL, 0};
#endif
	const size_t total = folder.len + separator.len + name.len + debug.len + 1;
	wchar_t* text = (wchar_t*)iw_arena_alloc_uninit(&scratch, total * sizeof(wchar_t), sizeof(wchar_t));
	if (text != NULL)
	{
		iw_wbuf b = iw_wbuf_make((iw_wslice){text, total});
		iw_wbuf_add(&b, folder);
		iw_wbuf_add(&b, separator);
		iw_wbuf_add(&b, name);
		iw_wbuf_add(&b, debug);
		SetWindowTextW(app.ui.main, iw_wbuf_text(&b).p);
	}
	iw_arena_free(&scratch);
}

void iw_ui_help(HWND owner, uint32_t context_id)
{
	iw_help_open(owner, context_id);
}
