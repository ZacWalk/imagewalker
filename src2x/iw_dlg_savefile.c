/* ImageWalker 2.0, 2.2 and 2.3 in C: the Save As dialog of a picture (ViewFileDialog.h's CImageFileDialog, IDD_IMAGEFILE_SAVE).

   The dialog is the system's file dialog, with the template IDD_IMAGEFILE_SAVE (its description, the format's settings panel
   and the note that a format has no options). Its filter is iw_loader_save_filter's, and its filter index is the format
   chosen: each SAVE loader in the filter's order (sorted by extension). When the type changes the file name takes the new
   extension, the default extension follows, the description is the format's, and the settings panel is the format's (the
   JPEG panel). The codec settings the panel edits are a copy, which OK commits to the settings; Cancel leaves them alone.

   The dialog opens on the picture's own format (initial_key), and on JPEG when that format has no filter entry. */

#include "iw_dlg.h"

#include "iw_app.h"
#include "iw_codec.h"
#include "iw_file.h"
#include "iw_sys.h"

#include "resource.h"

#include <commdlg.h>
#include <windows.h>

#define IW_SAVE_HELP_CONTEXT 131091 /* helpids.h: HELP_IMAGE_LOADER */
#define IW_SAVE_FILE_CAP 1024
#define IW_SAVE_LOADER_CAP 64

typedef struct iw_save_state
{
	HWND owner;
	iw_wstring filter;                            /* the Save As filter, double NUL terminated */
	const iw_loader* loaders[IW_SAVE_LOADER_CAP]; /* the SAVE loaders in the filter's order */
	size_t loader_count;
	iw_codec_settings codec;        /* the panel's copy, committed by OK */
	HWND panel;                     /* the JPEG settings panel, or null */
	wchar_t file[IW_SAVE_FILE_CAP]; /* the file name the system edits */
} iw_save_state;

/* The order of the filter's entries: by extension, ordinal (the extensions are upper case). */
static bool iw_save_before(const iw_loader* a, const iw_loader* b)
{
	const iw_wstring x = a->extension_default;
	const iw_wstring y = b->extension_default;
	const size_t n = x.len < y.len ? x.len : y.len;
	for (size_t i = 0; i < n; ++i)
	{
		if (x.p[i] != y.p[i]) return x.p[i] < y.p[i];
	}
	return x.len < y.len;
}

static void iw_save_collect(iw_save_state* state)
{
	size_t total = 0;
	const iw_loader* all = iw_loaders(&total);
	state->loader_count = 0;
	for (size_t i = 0; i < total && state->loader_count < IW_SAVE_LOADER_CAP; ++i)
	{
		if ((all[i].flags & IW_LOADER_SAVE) != 0) state->loaders[state->loader_count++] = &all[i];
	}
	for (size_t i = 1; i < state->loader_count; ++i)
	{
		const iw_loader* item = state->loaders[i];
		size_t j = i;
		while (j > 0 && iw_save_before(item, state->loaders[j - 1]))
		{
			state->loaders[j] = state->loaders[j - 1];
			--j;
		}
		state->loaders[j] = item;
	}
}

/* The 1-based filter index of a loader key or extension, or 0 when no save filter has it. */
static uint32_t iw_save_index_of(const iw_save_state* state, iw_wstring name)
{
	for (size_t i = 0; i < state->loader_count; ++i)
	{
		const iw_loader* loader = state->loaders[i];
		if (iw_wstring_eq_ci(loader->key, name) || iw_wstring_eq_ci(loader->extension_default, name))
		{
			return (uint32_t)(i + 1);
		}
	}
	return 0;
}

static bool iw_save_is_jpeg(const iw_loader* loader)
{
	return loader != NULL && iw_wstring_eq(loader->key, IW_WSTR("JointPhotographicExpertsGroupJFIF"));
}

/* The file name with the format's extension: the base of the name the edit holds, then the new extension (the legacy's
   _tmakepath of the file name and the extension, which drops the folder). Done only when the name has an extension. */
static void iw_save_rename_for_type(HWND parent, const iw_loader* loader)
{
	wchar_t path[MAX_PATH];
	if (SendMessageW(parent, CDM_GETFILEPATH, (WPARAM)MAX_PATH, (LPARAM)path) < 0) return;

	const wchar_t* leaf = path;
	for (const wchar_t* p = path; *p != L'\0'; ++p)
	{
		if (*p == L'\\' || *p == L'/') leaf = p + 1;
	}
	const wchar_t* dot = NULL;
	for (const wchar_t* p = leaf; *p != L'\0'; ++p)
	{
		if (*p == L'.') dot = p;
	}
	if (dot == NULL) return;

	wchar_t out[MAX_PATH];
	size_t at = 0;
	for (const wchar_t* p = leaf; p < dot && at + 1 < MAX_PATH; ++p) out[at++] = *p;
	if (at + 1 < MAX_PATH) out[at++] = L'.';
	const wchar_t* ext = loader->extension_default.p;
	if (ext != NULL && *ext == L'.') ++ext;
	while (ext != NULL && *ext != L'\0' && at + 1 < MAX_PATH) out[at++] = *ext++;
	out[at] = L'\0';
	SetDlgItemTextW(parent, edt1, out);
}

/* The type of the file changed (or the dialog opened): the extension, the default extension, the description and the
   settings panel follow the format (OnTypeChange). */
static void iw_save_type_changed(iw_save_state* state, HWND window, uint32_t filter_index)
{
	const HWND parent = GetParent(window);
	const iw_loader* loader = (filter_index >= 1 && filter_index <= state->loader_count)
	                              ? state->loaders[filter_index - 1]
	                              : NULL;
	if (loader == NULL) return;

	iw_save_rename_for_type(parent, loader);
	SendMessageW(parent, CDM_SETDEFEXT, 0, (LPARAM)loader->extension_default.p);
	SetDlgItemTextW(window, IDC_DESCRIPTION, loader->description.p);

	/* The panel belongs to the format, so it is made again whenever the format changes. */
	if (state->panel != NULL)
	{
		DestroyWindow(state->panel);
		state->panel = NULL;
	}
	const HWND host = GetDlgItem(window, IDC_SETTINGS_HOST);
	if (host != NULL) ShowWindow(host, SW_HIDE);
	if (iw_save_is_jpeg(loader) && host != NULL)
	{
		RECT rc;
		GetWindowRect(host, &rc);
		MapWindowPoints(NULL, window, (LPPOINT)&rc, 2);
		state->panel = iw_dlg_jpeg_panel_create(window, &state->codec);
		if (state->panel != NULL)
			SetWindowPos(state->panel, HWND_TOP, rc.left, rc.top, 0, 0, SWP_NOSIZE | SWP_SHOWWINDOW);
	}
	const HWND none = GetDlgItem(window, IDC_NO_OPTIONS);
	if (none != NULL) ShowWindow(none, state->panel != NULL ? SW_HIDE : SW_SHOW);
}

static UINT_PTR CALLBACK iw_save_hook(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	(void)wparam;
	iw_save_state* state = (iw_save_state*)GetWindowLongPtrW(window, DWLP_USER);

	switch (message)
	{
	case WM_INITDIALOG:
	{
		const OPENFILENAMEW* ofn = (const OPENFILENAMEW*)lparam;
		state = (iw_save_state*)ofn->lCustData;
		SetWindowLongPtrW(window, DWLP_USER, (LONG_PTR)state);
		/* The file name takes the extension of the chosen format before the edit shows it (OnInitDialog). */
		iw_save_type_changed(state, window, ofn->nFilterIndex);
		return TRUE;
	}

	case WM_NOTIFY:
	{
		const OFNOTIFYW* notify = (const OFNOTIFYW*)lparam;
		if (state == NULL) return 0;
		switch (notify->hdr.code)
		{
		case CDN_TYPECHANGE: iw_save_type_changed(state, window, notify->lpOFN->nFilterIndex); break;
		case CDN_HELP: iw_help_open(state->owner, IW_SAVE_HELP_CONTEXT); break;
		}
		return 0;
	}
	}
	return 0;
}

bool iw_dlg_save_file(HWND owner, iw_wstring initial_path, iw_wstring initial_key, iw_arena* a, iw_wstring* path,
                      const iw_loader** loader)
{
	iw_arena scratch;
	iw_arena_init_growable(&scratch, 0);

	iw_save_state state;
	memset(&state, 0, sizeof state);
	state.owner = owner;
	state.codec = app.settings.codec;
	iw_save_collect(&state);

	uint32_t default_index = 0;
	if (iw_loader_save_filter(&scratch, &state.filter, &default_index) != IW_OK)
	{
		iw_arena_free(&scratch);
		return false;
	}

	/* The picture's own format is the first choice; JPEG is the default for a picture that has none. */
	uint32_t index = iw_save_index_of(&state, initial_key);
	if (index == 0) index = iw_save_index_of(&state, IW_WSTR("JPG"));
	if (index == 0) index = default_index + 1;

	const size_t length = initial_path.len < IW_SAVE_FILE_CAP - 1 ? initial_path.len : IW_SAVE_FILE_CAP - 1;
	if (length > 0) memcpy(state.file, initial_path.p, length * sizeof(wchar_t));
	state.file[length] = L'\0';

	OPENFILENAMEW ofn;
	memset(&ofn, 0, sizeof ofn);
	ofn.lStructSize = sizeof ofn;
	ofn.hwndOwner = owner;
	ofn.hInstance = app.ui.instance;
	ofn.lpstrFilter = state.filter.p;
	ofn.nFilterIndex = index;
	ofn.lpstrFile = state.file;
	ofn.nMaxFile = IW_SAVE_FILE_CAP;
	ofn.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_ENABLETEMPLATE | OFN_EXPLORER | OFN_SHOWHELP | OFN_ENABLEHOOK;
	ofn.lpTemplateName = MAKEINTRESOURCEW(IDD_IMAGEFILE_SAVE);
	ofn.lpfnHook = iw_save_hook;
	ofn.lCustData = (LPARAM)&state;

	const bool chosen = GetSaveFileNameW(&ofn) != FALSE;
	if (chosen)
	{
		/* The panel's settings are committed only when the save is confirmed, as CDN_FILEOK did in the legacy. */
		app.settings.codec = state.codec;
		const size_t n = wcslen(state.file);
		*path = iw_arena_wstring(a, (iw_wstring){state.file, n});
		const uint32_t picked = ofn.nFilterIndex;
		*loader = (picked >= 1 && picked <= state.loader_count) ? state.loaders[picked - 1] : NULL;
	}
	iw_arena_free(&scratch);
	return chosen && *loader != NULL;
}
