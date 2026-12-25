/* ImageWalker 2.0, 2.2 and 2.3 in C: Rename (ViewRenameDlg.h, IDD_RENAME_SINGLE and IDD_RENAME; ViewNormal.h's RenameSelection and
   the batch of RenameCopies.h's CRenameSelected).

   One selected file is renamed in place: its name and its extension are edited separately, and OK asks the shell to rename it,
   which refuses a name that is taken. Several selected files get renamed copies: the template (a run of '#' is the number, '?'
   is the file's own name) and the start number are edited, the plan's names are listed with their problems, and Copy makes
   the copies (iw_rename_plan_copy), which never replace a file. The template and the start are kept in the settings when the
   user chooses Copy. */

#include "iw_dlg.h"

#include "iw_app.h"
#include "iw_folder.h"
#include "iw_rename.h"
#include "iw_shell.h"
#include "iw_sys.h"
#include "iw_ui.h"

#include "resource.h"

#include <commctrl.h>
#include <shlobj.h>
#include <windows.h>

#define IW_RENAME_HELP_CONTEXT 131250 /* helpids.h: HELP_TOOL_RENAME */
#define IW_RENAME_START_MAX 999999

/* ---- One file: the name and the extension ------------------------------------------------------------------------------- */

typedef struct iw_rename_single
{
	iw_arena* arena;
	iw_wstring base;
	iw_wstring ext;
	iw_wstring result; /* the name the user kept on OK, joined in the arena */
} iw_rename_single;

static INT_PTR CALLBACK iw_rename_single_proc(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
	iw_rename_single* state = (iw_rename_single*)GetWindowLongPtrW(dialog, DWLP_USER);

	switch (message)
	{
	case WM_INITDIALOG:
		state = (iw_rename_single*)lparam;
		SetWindowLongPtrW(dialog, DWLP_USER, (LONG_PTR)state);
		iw_dlg_center(dialog, GetWindow(dialog, GW_OWNER));
		iw_dlg_set_item_text(dialog, IDC_NAME, state->base);
		iw_dlg_set_item_text(dialog, IDC_EXTENSION, state->ext);
		return TRUE;

	case WM_COMMAND:
		if (LOWORD(wparam) == IDOK && state != NULL)
		{
			const iw_wstring base = iw_dlg_item_text(state->arena, dialog, IDC_NAME);
			const iw_wstring ext = iw_dlg_item_text(state->arena, dialog, IDC_EXTENSION);
			state->result = iw_rename_join(state->arena, base, ext);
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

bool iw_dlg_rename_single(HWND owner, iw_arena* a, iw_wstring name, iw_wstring* out_name)
{
	iw_rename_single state;
	memset(&state, 0, sizeof state);
	state.arena = a;
	iw_rename_split_name(name, &state.base, &state.ext);

	const INT_PTR answer = DialogBoxParamW(app.ui.instance, MAKEINTRESOURCEW(IDD_RENAME_SINGLE), owner,
	                                       iw_rename_single_proc, (LPARAM)&state);
	if (answer != IDOK || state.result.p == NULL) return false;
	*out_name = state.result;
	return true;
}

/* ---- Several files: renamed copies ---------------------------------------------------------------------------------------- */

typedef struct iw_rename_copies
{
	iw_arena* arena; /* the dialog's text */
	iw_rename_plan* plan;
	iw_wstring templ; /* the template the user last had, NUL terminated */
	int32_t start;    /* the start number the user last had */
	bool ready;       /* the list is filled; edits before it are not previewed */
	bool ok;
} iw_rename_copies;

static void iw_rename_copies_preview(iw_rename_copies* state, HWND dialog)
{
	if (!state->ready) return;

	state->templ = iw_dlg_item_text(state->arena, dialog, IDC_TEMPLATE);
	BOOL translated = FALSE;
	const UINT typed = GetDlgItemInt(dialog, IDC_START_AT, &translated, FALSE);
	const bool start_valid = translated && typed <= IW_RENAME_START_MAX;
	if (start_valid) state->start = (int32_t)typed;

	iw_rename_plan_build(state->plan, state->templ, state->start);

	size_t problems = 0;
	size_t changed = 0;
	const HWND list = GetDlgItem(dialog, IDC_RENAME_LIST);
	SendMessageW(list, WM_SETREDRAW, FALSE, 0);
	for (size_t i = 0; i < state->plan->count; ++i)
	{
		const iw_rename_item* item = &state->plan->items[i];
		const bool unchanged = iw_wstring_eq(item->new_name, item->name);
		LVITEMW cell;
		memset(&cell, 0, sizeof cell);
		cell.mask = LVIF_TEXT;
		cell.iItem = (int)i;
		cell.iSubItem = 1;
		cell.pszText = item->problem.len == 0 && !unchanged ? (wchar_t*)item->new_name.p : L"";
		SendMessageW(list, LVM_SETITEMTEXTW, i, (LPARAM)&cell);
		cell.iSubItem = 2;
		cell.pszText = (wchar_t*)item->problem.p;
		SendMessageW(list, LVM_SETITEMTEXTW, i, (LPARAM)&cell);
		if (item->problem.len > 0) ++problems;
		else if (!unchanged) ++changed;
	}
	SendMessageW(list, WM_SETREDRAW, TRUE, 0);

	const size_t total = state->plan->count;
	const wchar_t* status = L"";
	wchar_t text[256];
	if (state->templ.len == 0) status = L"Type a template above.";
	else if (!start_valid) status = L"Enter a starting number from 0 to 999999.";
	else if (problems > 0)
	{
		swprintf_s(text, 256, L"%zu of %zu names cannot be used. No copies will be made.", problems, total);
		status = text;
	}
	else if (changed == 0) status = L"Every file already has the name this template gives it.";
	else
	{
		swprintf_s(text, 256, L"%zu of %zu files will be copied. Originals stay in place.", changed, total);
		status = text;
	}
	SetDlgItemTextW(dialog, IDC_RENAME_STATUS, status);
	EnableWindow(GetDlgItem(dialog, IDOK), state->templ.len > 0 && start_valid && problems == 0 && changed > 0);
}

static void iw_rename_copies_fill(iw_rename_copies* state, HWND dialog)
{
	const HWND list = GetDlgItem(dialog, IDC_RENAME_LIST);
	SendMessageW(list, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_LABELTIP);

	LVCOLUMNW column;
	memset(&column, 0, sizeof column);
	column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
	column.fmt = LVCFMT_LEFT;
	column.cx = 130;
	column.pszText = L"Original";
	SendMessageW(list, LVM_INSERTCOLUMNW, 0, (LPARAM)&column);
	column.cx = 130;
	column.pszText = L"Copy name";
	SendMessageW(list, LVM_INSERTCOLUMNW, 1, (LPARAM)&column);
	column.cx = 150;
	column.pszText = L"Problem";
	SendMessageW(list, LVM_INSERTCOLUMNW, 2, (LPARAM)&column);

	for (size_t i = 0; i < state->plan->count; ++i)
	{
		LVITEMW row;
		memset(&row, 0, sizeof row);
		row.mask = LVIF_TEXT;
		row.iItem = (int)i;
		row.pszText = (wchar_t*)state->plan->items[i].name.p;
		SendMessageW(list, LVM_INSERTITEMW, 0, (LPARAM)&row);
	}
}

static INT_PTR CALLBACK iw_rename_copies_proc(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
	iw_rename_copies* state = (iw_rename_copies*)GetWindowLongPtrW(dialog, DWLP_USER);

	switch (message)
	{
	case WM_INITDIALOG:
		state = (iw_rename_copies*)lparam;
		SetWindowLongPtrW(dialog, DWLP_USER, (LONG_PTR)state);
		iw_dlg_center(dialog, GetWindow(dialog, GW_OWNER));
		iw_rename_copies_fill(state, dialog);
		SendDlgItemMessageW(dialog, IDC_START_AT_PICK, UDM_SETRANGE32, 0, IW_RENAME_START_MAX);
		SetDlgItemTextW(dialog, IDC_TEMPLATE, state->templ.p);
		SetDlgItemInt(dialog, IDC_START_AT, (UINT)state->start, FALSE);
		state->ready = true;
		iw_rename_copies_preview(state, dialog);
		return TRUE;

	case WM_COMMAND:
	{
		if (state == NULL) return FALSE;
		const UINT id = LOWORD(wparam);
		const UINT code = HIWORD(wparam);
		if ((id == IDC_TEMPLATE || id == IDC_START_AT) && code == EN_CHANGE)
		{
			iw_rename_copies_preview(state, dialog);
			return TRUE;
		}
		if (id == IDOK)
		{
			/* The button is disabled unless the plan can be made; the preview keeps it in step with the text. */
			iw_rename_copies_preview(state, dialog);
			if (!IsWindowEnabled(GetDlgItem(dialog, IDOK))) return TRUE;
			state->ok = true;
			EndDialog(dialog, IDOK);
			return TRUE;
		}
		if (id == IDCANCEL)
		{
			EndDialog(dialog, IDCANCEL);
			return TRUE;
		}
		if (id == IDHELP)
		{
			iw_help_open(dialog, IW_RENAME_HELP_CONTEXT);
			return TRUE;
		}
		return FALSE;
	}
	}
	return FALSE;
}

/* The batch dialog: the plan is the caller's, and the template and the start are read back on OK. */
bool iw_dlg_rename_copies(HWND owner, iw_rename_plan* plan, iw_arena* scratch, iw_wstring* templ, int32_t* start)
{
	iw_rename_copies state;
	memset(&state, 0, sizeof state);
	state.arena = scratch;
	state.plan = plan;
	state.templ = iw_arena_wstring(scratch, *templ);
	state.start = *start;

	const INT_PTR answer = DialogBoxParamW(app.ui.instance, MAKEINTRESOURCEW(IDD_RENAME), owner, iw_rename_copies_proc,
	                                       (LPARAM)&state);
	if (answer != IDOK || !state.ok) return false;
	*templ = state.templ;
	*start = state.start;
	return true;
}

/* ---- The command ------------------------------------------------------------------------------------------------------- */

/* The open folder is read again after a rename, as UpdateSelectedItems did. A failed read is left to the folder watch. */
static void iw_rename_refresh(void)
{
	iw_error error;
	memset(&error, 0, sizeof error);
	(void)iw_folder_refresh(&app.folder, false, &error);
}

/* The item is held as the legacy's FolderItemPtr held it: its folder, PIDL and name are copied before the dialog, whose
   message loop can let a refresh replace the listing they came from. */
static void iw_rename_single_selected(HWND owner, int32_t index)
{
	iw_item item;
	if (!iw_folder_item(&app.folder, (size_t)index, &item)) return;

	iw_arena a;
	iw_arena_init_growable(&a, 0);
	const iw_wstring old_name = iw_arena_wstring(&a, item.name);
	LPITEMIDLIST child = iw_pidl_copy(item.pidl);
	IShellFolder* parent = item.parent;
	if (child == NULL || parent == NULL || (item.name.len > 0 && old_name.p == NULL))
	{
		iw_pidl_free(child);
		iw_arena_free(&a);
		return;
	}
	parent->lpVtbl->AddRef(parent);

	iw_wstring name = {NULL, 0};
	if (iw_dlg_rename_single(owner, &a, old_name, &name))
	{
		LPITEMIDLIST renamed = NULL;
		if (iw_rename_item_shell(owner, parent, child, name, &renamed) == IW_OK)
		{
			iw_pidl_free(renamed);
			iw_rename_refresh();
		}
		else
		{
			iw_ui_message(owner, iw_dlg_string(&a, IDS_FAILEDTO_RENAME), IW_WSTR("ImageWalker"),
			              MB_ICONHAND | MB_OK | MB_HELP);
		}
	}
	parent->lpVtbl->Release(parent);
	iw_pidl_free(child);
	iw_arena_free(&a);
}

static void iw_rename_batch_selected(HWND owner)
{
	iw_arena a;
	iw_arena_init_growable(&a, 0);

	/* The selected files, not folders, in the listing's order. */
	const size_t count = iw_folder_count(&app.folder);
	iw_wstring* paths = (iw_wstring*)iw_arena_array(&a, count, sizeof(iw_wstring), _Alignof(iw_wstring));
	size_t n = 0;
	for (size_t i = 0; paths != NULL && i < count; ++i)
	{
		iw_item item;
		if (!iw_folder_item(&app.folder, i, &item)) continue;
		if ((item.flags & IW_ITEM_SELECTED) == 0 || (item.shell_attributes & SFGAO_FOLDER) != 0) continue;
		paths[n++] = item.path;
	}

	if (n > 0)
	{
		iw_rename_plan plan;
		memset(&plan, 0, sizeof plan);
		if (iw_rename_plan_begin(&plan, paths, n) == IW_OK)
		{
			iw_wstring templ = iw_arena_wstring(&a, app.settings.rename.name_template);
			int32_t start = app.settings.rename.position < 1 ? 1 : app.settings.rename.position;
			if (iw_dlg_rename_copies(owner, &plan, &a, &templ, &start))
			{
				app.settings.rename.name_template = iw_arena_wstring(&app.settings.strings, templ);
				app.settings.rename.position = start;

				size_t copied = 0;
				iw_wstring failed = {NULL, 0};
				iw_rename_plan_copy(&a, &plan, &copied, &failed);
				if (failed.len > 0)
				{
					wchar_t message[1024];
					swprintf_s(message, sizeof message / sizeof message[0],
					           L"%zu copies were created. Originals stay in place.\n\nCould not create: %.*ls", copied,
					           (int)failed.len, failed.p);
					iw_ui_message(owner, iw_wstring_cstr(message), IW_WSTR("ImageWalker"),
					              MB_ICONHAND | MB_OK | MB_HELP);
				}
				iw_rename_refresh();
			}
		}
		iw_rename_plan_free(&plan);
	}
	iw_arena_free(&a);
}

void iw_dlg_rename_selection(HWND owner)
{
	const size_t selected = iw_folder_selected_count(&app.folder);
	if (selected > 1)
	{
		iw_rename_batch_selected(owner);
		return;
	}
	const int32_t focus = iw_folder_focus(&app.folder);
	if (focus >= 0) iw_rename_single_selected(owner, focus);
}
