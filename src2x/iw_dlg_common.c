/* ImageWalker 2.0, 2.2 and 2.3 in C: the helpers the dialogs share, and the commands they claim (WP10).

   The text helpers copy the string table into arenas and fill its printf-style %s fields. The layout helper centres a dialog
   on its owner as ATL's CenterWindow did, and the message pump is the legacy's PumpMessages, which keeps a progress dialog
   answering while work runs on the UI thread. The loader list and the JPEG settings panel are the two controls every dialog
   that saves a picture hosts (CImageLoaderDlgImpl and CJpegSettingsPanel). At the end, iw_dlg_claim_commands registers the
   handlers of the commands that no view answers (About, Options, Arrange Icons, Tag, Rename, the three tools and, in 2.3,
   Edit Description); each handler runs its dialog, and the state of each follows the legacy's rule for its window. */

#include "iw_dlg.h"

#include "iw_app.h"
#include "iw_codec.h"
#include "iw_folder.h"
#include "iw_shell.h"
#include "iw_sys.h"
#include "iw_tool.h"
#include "iw_toolbar.h"
#include "iw_ui.h"

#include "resource.h"

#include <commctrl.h>
#include <shlobj.h>
#include <windows.h>

/* The JPEG loader's key: the one loader whose settings panel the dialogs host (CLoadAny::CreateSettingsWindow). */
#define IW_DLG_JPEG_KEY L"JointPhotographicExpertsGroupJFIF"

/* ---- Text ------------------------------------------------------------------------------------------------------------- */

#define IW_DLG_STRING_CAP 1024

iw_wstring iw_dlg_string(iw_arena* a, uint32_t id)
{
	wchar_t text[IW_DLG_STRING_CAP];
	iw_wstring out = {NULL, 0};
	const int n = LoadStringW(app.ui.instance, id, text, (int)(sizeof text / sizeof text[0]));
	if (n <= 0) return out;
	return iw_arena_wstring(a, (iw_wstring){text, (size_t)n});
}

/* Walks a format, copying it into out when out is not null. Each %s takes the next argument; a %s with no argument left,
   and every other character, is copied as it is. Returns the length of the result. */
static size_t iw_dlg_format_walk(iw_wstring format, const iw_wstring* args, size_t count, wchar_t* out)
{
	size_t length = 0;
	size_t next = 0;
	for (size_t i = 0; i < format.len; ++i)
	{
		if (format.p[i] == L'%' && i + 1 < format.len && format.p[i + 1] == L's' && next < count)
		{
			const iw_wstring arg = args[next++];
			if (out != NULL && arg.len > 0) memcpy(out + length, arg.p, arg.len * sizeof(wchar_t));
			length += arg.len;
			++i;
			continue;
		}
		if (out != NULL) out[length] = format.p[i];
		++length;
	}
	return length;
}

iw_wstring iw_dlg_format(iw_arena* a, iw_wstring format, const iw_wstring* args, size_t count)
{
	iw_wstring out = {NULL, 0};
	const size_t length = iw_dlg_format_walk(format, args, count, NULL);
	size_t bytes;
	if (!iw_add_size(length, 1, &bytes) || !iw_mul_size(bytes, sizeof(wchar_t), &bytes))
	{
		a->failed = true;
		return out;
	}
	wchar_t* p = (wchar_t*)iw_arena_alloc_uninit(a, bytes, sizeof(wchar_t));
	if (p == NULL) return out;
	iw_dlg_format_walk(format, args, count, p);
	p[length] = L'\0';
	out.p = p;
	out.len = length;
	return out;
}

iw_wstring iw_dlg_item_text(iw_arena* a, HWND dialog, int id)
{
	iw_wstring out = {NULL, 0};
	const HWND control = GetDlgItem(dialog, id);
	if (control == NULL) return out;
	const int n = GetWindowTextLengthW(control);
	wchar_t* p = (wchar_t*)iw_arena_alloc_uninit(a, ((size_t)n + 1) * sizeof(wchar_t), sizeof(wchar_t));
	if (p == NULL) return out;
	const int got = GetWindowTextW(control, p, n + 1);
	p[got] = L'\0';
	out.p = p;
	out.len = (size_t)got;
	return out;
}

void iw_dlg_set_item_text(HWND dialog, int id, iw_wstring text)
{
	SetDlgItemTextW(dialog, id, text.p != NULL ? text.p : L"");
}

/* ---- Layout and messages ---------------------------------------------------------------------------------------------- */

void iw_dlg_center(HWND dialog, HWND owner)
{
	RECT dlg;
	if (!GetWindowRect(dialog, &dlg)) return;
	const int width = dlg.right - dlg.left;
	const int height = dlg.bottom - dlg.top;

	RECT area;
	RECT anchor;
	if (owner != NULL && IsWindow(owner) && GetWindowRect(owner, &anchor))
	{
		area = anchor;
	}
	else
	{
		MONITORINFO info = {sizeof info};
		if (!GetMonitorInfoW(MonitorFromWindow(dialog, MONITOR_DEFAULTTOPRIMARY), &info)) return;
		area = info.rcWork;
	}

	int x = area.left + (area.right - area.left - width) / 2;
	int y = area.top + (area.bottom - area.top - height) / 2;

	/* Kept on the monitor the dialog lands on, so it is never off the screen (ATL's CenterWindow clamps the same way). */
	RECT centred = {x, y, x + width, y + height};
	MONITORINFO info = {sizeof info};
	if (GetMonitorInfoW(MonitorFromRect(&centred, MONITOR_DEFAULTTONEAREST), &info))
	{
		if (x < info.rcWork.left) x = info.rcWork.left;
		if (y < info.rcWork.top) y = info.rcWork.top;
		if (x + width > info.rcWork.right) x = info.rcWork.right - width;
		if (y + height > info.rcWork.bottom) y = info.rcWork.bottom - height;
	}

	SetWindowPos(dialog, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void iw_dlg_pump(HWND dialog)
{
	MSG msg;
	while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
	{
		/* A quit posted by the frame is put back for the loop that owns it, rather than lost in here. */
		if (msg.message == WM_QUIT)
		{
			PostQuitMessage((int)msg.wParam);
			break;
		}
		if (dialog != NULL && IsDialogMessageW(dialog, &msg)) continue;
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
}

void iw_dlg_open_url(HWND owner, iw_wstring url)
{
	iw_arena scratch;
	iw_arena_init_growable(&scratch, 0);
	iw_shell_open_url(owner, &scratch, url);
	iw_arena_free(&scratch);
}

/* ---- The loader list (CImageLoaderDlgImpl) ---------------------------------------------------------------------------- */

/* ImageIndex::Loader (ViewIcons.h): the glyph every format carries in the list. */
#define IW_DLG_LOADER_IMAGE 74

static bool iw_dlg_has_settings(const iw_loader* loader)
{
	return loader != NULL && iw_wstring_eq(loader->key, IW_WSTR(IW_DLG_JPEG_KEY));
}

void iw_dlg_loaders_init(iw_dlg_loaders* list, HWND dialog, int combo_id, int host_id, int none_id,
                         iw_codec_settings* codec, iw_wstring default_key)
{
	memset(list, 0, sizeof *list);
	list->dialog = dialog;
	list->combo = GetDlgItem(dialog, combo_id);
	list->host = GetDlgItem(dialog, host_id);
	list->none = GetDlgItem(dialog, none_id);
	list->codec = codec;
	SendMessageW(list->combo, CBEM_SETIMAGELIST, 0, (LPARAM)iw_toolbar_glyphs());

	size_t count = 0;
	const iw_loader* loaders = iw_loaders(&count);
	const iw_loader* match = NULL;
	const iw_loader* first = NULL;

	for (size_t i = 0; i < count; ++i)
	{
		const iw_loader* loader = &loaders[i];
		if ((loader->flags & IW_LOADER_SAVE) == 0) continue;
		if (first == NULL) first = loader;

		/* "EXT - Title", the way the combo has always named a format. */
		wchar_t text[256];
		iw_wbuf b = iw_wbuf_make((iw_wslice){text, sizeof text / sizeof text[0]});
		iw_wbuf_add(&b, loader->extension_default);
		iw_wbuf_add(&b, IW_WSTR(" - "));
		iw_wbuf_add(&b, loader->title);

		COMBOBOXEXITEMW item;
		memset(&item, 0, sizeof item);
		item.mask = CBEIF_TEXT | CBEIF_LPARAM | CBEIF_IMAGE | CBEIF_SELECTEDIMAGE;
		item.pszText = text;
		item.cchTextMax = (int)b.len;
		item.lParam = (LPARAM)loader;
		item.iImage = IW_DLG_LOADER_IMAGE;
		item.iSelectedImage = IW_DLG_LOADER_IMAGE;
		item.iItem = -1;
		SendMessageW(list->combo, CBEM_INSERTITEMW, 0, (LPARAM)&item);

		if (match == NULL &&
		    (iw_wstring_eq_ci(loader->key, default_key) || iw_wstring_eq_ci(loader->extension_default, default_key)))
		{
			match = loader;
		}
	}

	if (match == NULL) match = first;
	const int n = (int)SendMessageW(list->combo, CB_GETCOUNT, 0, 0);
	int select = 0;
	for (int i = 0; i < n; ++i)
	{
		if (SendMessageW(list->combo, CB_GETITEMDATA, (WPARAM)i, 0) == (LRESULT)match)
		{
			select = i;
			break;
		}
	}
	SendMessageW(list->combo, CB_SETCURSEL, (WPARAM)select, 0);
	iw_dlg_loaders_changed(list);
}

void iw_dlg_loaders_changed(iw_dlg_loaders* list)
{
	const LRESULT n = SendMessageW(list->combo, CB_GETCURSEL, 0, 0);
	list->chosen = n == CB_ERR ? NULL : (const iw_loader*)SendMessageW(list->combo, CB_GETITEMDATA, (WPARAM)n, 0);

	/* The panel belongs to the format, so it is made again whenever the format changes. */
	if (list->panel != NULL)
	{
		DestroyWindow(list->panel);
		list->panel = NULL;
	}
	if (list->host != NULL) ShowWindow(list->host, SW_HIDE);

	if (iw_dlg_has_settings(list->chosen) && list->host != NULL)
	{
		RECT rc;
		GetWindowRect(list->host, &rc);
		MapWindowPoints(NULL, list->dialog, (LPPOINT)&rc, 2);
		list->panel = iw_dlg_jpeg_panel_create(list->dialog, list->codec);
		if (list->panel != NULL)
		{
			/* Without it the dialog manager will not tab into the panel. */
			SetWindowLongPtrW(list->panel, GWL_EXSTYLE,
			                  GetWindowLongPtrW(list->panel, GWL_EXSTYLE) | (LONG_PTR)WS_EX_CONTROLPARENT);
			SetWindowPos(list->panel, HWND_TOP, rc.left, rc.top, 0, 0, SWP_NOSIZE | SWP_SHOWWINDOW);
		}
	}
	if (list->none != NULL) ShowWindow(list->none, list->panel != NULL ? SW_HIDE : SW_SHOW);
}

const iw_loader* iw_dlg_loaders_selected(const iw_dlg_loaders* list)
{
	return list->chosen;
}

/* ---- The JPEG settings panel (CJpegSettingsPanel) ---------------------------------------------------------------------- */

/* Set while the panel writes its own controls, so the notifications those writes cause are not read back. The dialogs that
   host the panel are modal, so one panel at a time is the only case. */
static bool iw_dlg_jpeg_setting;

static INT_PTR CALLBACK iw_dlg_jpeg_proc(HWND panel, UINT message, WPARAM wparam, LPARAM lparam)
{
	iw_codec_settings* settings = (iw_codec_settings*)GetWindowLongPtrW(panel, DWLP_USER);

	switch (message)
	{
	case WM_INITDIALOG:
	{
		settings = (iw_codec_settings*)lparam;
		SetWindowLongPtrW(panel, DWLP_USER, (LONG_PTR)settings);

		const bool was = iw_dlg_jpeg_setting;
		iw_dlg_jpeg_setting = true;
		const HWND track = GetDlgItem(panel, IDC_QUALITY_SLIDER);
		SendMessageW(track, TBM_SETRANGE, TRUE, MAKELONG(1, 100));
		SendMessageW(track, TBM_SETPAGESIZE, 0, 10);
		SendMessageW(track, TBM_SETLINESIZE, 0, 1);
		SendMessageW(track, TBM_SETTICFREQ, 10, 0);
		SendMessageW(track, TBM_SETPOS, TRUE, (LPARAM)settings->quality);
		SetDlgItemInt(panel, IDC_QUALITY, (UINT)settings->quality, FALSE);
		CheckDlgButton(panel, IDC_OPTIMIZE, settings->optimize ? BST_CHECKED : BST_UNCHECKED);
		CheckDlgButton(panel, IDC_PROGRESSIVE, settings->progressive ? BST_CHECKED : BST_UNCHECKED);
		iw_dlg_jpeg_setting = was;
		return TRUE;
	}

	case WM_HSCROLL:
	{
		const HWND slider = (HWND)lparam;
		if (slider == NULL || slider != GetDlgItem(panel, IDC_QUALITY_SLIDER) || settings == NULL) return FALSE;

		const bool was = iw_dlg_jpeg_setting;
		iw_dlg_jpeg_setting = true;
		settings->quality = (int32_t)SendMessageW(slider, TBM_GETPOS, 0, 0);
		SetDlgItemInt(panel, IDC_QUALITY, (UINT)settings->quality, FALSE);
		iw_dlg_jpeg_setting = was;
		return TRUE;
	}

	case WM_COMMAND:
	{
		if (settings == NULL || iw_dlg_jpeg_setting) return FALSE;
		const UINT id = LOWORD(wparam);
		const UINT code = HIWORD(wparam);

		if (id == IDC_QUALITY && code == EN_CHANGE)
		{
			/* The edit is not rewritten here: a half-typed number is the user's to finish. */
			wchar_t text[32];
			const int n = GetDlgItemTextW(panel, IDC_QUALITY, text, (int)(sizeof text / sizeof text[0]));
			const int32_t value = iw_parse_long((iw_wstring){text, (size_t)n});
			iw_dlg_jpeg_setting = true;
			settings->quality = value < 1 ? 1 : (value > 100 ? 100 : value);
			SendMessageW(GetDlgItem(panel, IDC_QUALITY_SLIDER), TBM_SETPOS, TRUE, (LPARAM)settings->quality);
			iw_dlg_jpeg_setting = false;
			return TRUE;
		}
		if ((id == IDC_OPTIMIZE || id == IDC_PROGRESSIVE) && code == BN_CLICKED)
		{
			settings->optimize = BST_CHECKED == IsDlgButtonChecked(panel, IDC_OPTIMIZE);
			settings->progressive = BST_CHECKED == IsDlgButtonChecked(panel, IDC_PROGRESSIVE);
			return TRUE;
		}
		return FALSE;
	}
	}
	return FALSE;
}

HWND iw_dlg_jpeg_panel_create(HWND parent, iw_codec_settings* settings)
{
	return CreateDialogParamW(app.ui.instance, MAKEINTRESOURCEW(IDD_JPEG_SETTINGS), parent, iw_dlg_jpeg_proc,
	                          (LPARAM)settings);
}

/* ---- The commands the dialogs claim ----------------------------------------------------------------------------------- */

static bool iw_dlg_cmd_about(void* ctx, uint32_t id)
{
	(void)ctx;
	(void)id;
	iw_dlg_about(app.ui.main);
	return true;
}

static bool iw_dlg_cmd_options(void* ctx, uint32_t id)
{
	(void)ctx;
	(void)id;
	if (iw_dlg_options(app.ui.main)) iw_frame_options_changed();
	return true;
}

static bool iw_dlg_cmd_convert(void* ctx, uint32_t id)
{
	(void)ctx;
	(void)id;
	iw_tool_convert_run(app.ui.main);
	return true;
}

static bool iw_dlg_cmd_jpeg(void* ctx, uint32_t id)
{
	(void)ctx;
	(void)id;
	iw_tool_jpeg_run(app.ui.main);
	return true;
}

static bool iw_dlg_cmd_resize(void* ctx, uint32_t id)
{
	(void)ctx;
	(void)id;
	iw_tool_resize_run(app.ui.main);
	return true;
}

static bool iw_dlg_cmd_arrange(void* ctx, uint32_t id)
{
	(void)ctx;
	(void)id;
	iw_dlg_arrange_more(app.ui.main);
	return true;
}

static bool iw_dlg_cmd_tag(void* ctx, uint32_t id)
{
	(void)ctx;
	(void)id;
	iw_dlg_tag_select(app.ui.main);
	return true;
}

static bool iw_dlg_cmd_rename(void* ctx, uint32_t id)
{
	(void)ctx;
	(void)id;
	iw_dlg_rename_selection(app.ui.main);
	return true;
}

/* The state rules are the legacy's. Options and About are always live. The items commands are live in the items modes,
   where the legacy's normal view answered them; Rename also needs the shell's rename or copy right on the selection. */
static bool iw_dlg_state_always(void* ctx, uint32_t id, bool* enabled, bool* checked)
{
	(void)ctx;
	(void)id;
	*enabled = true;
	*checked = false;
	return true;
}

static bool iw_dlg_state_items(void* ctx, uint32_t id, bool* enabled, bool* checked)
{
	(void)ctx;
	(void)id;
	*enabled = iw_frame_items_mode();
	*checked = false;
	return true;
}

static bool iw_dlg_state_rename(void* ctx, uint32_t id, bool* enabled, bool* checked)
{
	(void)ctx;
	(void)id;
	const size_t selected = iw_folder_selected_count(&app.folder);
	const uint32_t attributes = iw_folder_selection_attributes(&app.folder);
	const uint32_t required = selected > 1 ? SFGAO_CANCOPY : SFGAO_CANRENAME;
	*enabled = iw_frame_items_mode() && selected > 0 && (attributes & required) != 0;
	*checked = false;
	return true;
}

static const iw_command_handler iw_dlg_handlers[] = {
	{ID_APP_ABOUT, ID_APP_ABOUT, iw_dlg_cmd_about, iw_dlg_state_always, NULL},
	{ID_TOOLS_OPTIONS, ID_TOOLS_OPTIONS, iw_dlg_cmd_options, iw_dlg_state_always, NULL},
	{ID_TOOLS_CONVERTIMAGES, ID_TOOLS_CONVERTIMAGES, iw_dlg_cmd_convert, iw_dlg_state_items, NULL},
	{ID_TOOLS_LOSSLESS, ID_TOOLS_LOSSLESS, iw_dlg_cmd_jpeg, iw_dlg_state_items, NULL},
	{ID_TOOLS_RESIZE, ID_TOOLS_RESIZE, iw_dlg_cmd_resize, iw_dlg_state_items, NULL},
	{ID_ARRANGEICONS_MORE, ID_ARRANGEICONS_MORE, iw_dlg_cmd_arrange, iw_dlg_state_items, NULL},
	{ID_TAG_SELECT, ID_TAG_SELECT, iw_dlg_cmd_tag, iw_dlg_state_items, NULL},
	{ID_BROWSE_RENAME, ID_BROWSE_RENAME, iw_dlg_cmd_rename, iw_dlg_state_rename, NULL},
};

bool iw_dlg_claim_commands(void)
{
	for (size_t i = 0; i < sizeof iw_dlg_handlers / sizeof iw_dlg_handlers[0]; ++i)
	{
		if (!iw_ui_register_command(&iw_dlg_handlers[i])) return false;
	}
	return true;
}
