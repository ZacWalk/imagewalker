/* ImageWalker 2.0, 2.2 and 2.3 in C: Arrange Icons' sort dialog (ViewSortDlg.h, IDD_SORT, and ViewNormal.h's ID_ARRANGEICONS_MORE).

   The combo lists the twelve keys in the legacy's order and sorts them by name (CBS_SORT); each entry keeps its key as its
   item data. The key and the direction shown are the folder's current ones. A key the list does not have selects the first
   entry, and OK keeps the key and the direction the user chose; Cancel changes nothing. */

#include "iw_dlg.h"

#include "iw_app.h"
#include "iw_folder.h"

#include "resource.h"

#include <windows.h>

typedef struct iw_sort_entry
{
	iw_sort_key key;
	uint32_t string_id; /* the key's name in the string table, or 0 when literal is used */
	const wchar_t* literal;
} iw_sort_entry;

/* The twelve entries of the dialog, in the order of ViewSortDlg.h. "Date Taken" is not in the string table. */
static const iw_sort_entry iw_sort_entries[] = {
	{IW_SORT_NAME, IDS_FILENAME, NULL},
	{IW_SORT_TYPE, IDS_FILETYPE, NULL},
	{IW_SORT_SIZE, IDS_FILESIZE, NULL},
	{IW_SORT_MODIFIED, IDS_FILEMODIFIED, NULL},
	{IW_SORT_CREATED, IDS_FILECREATED, NULL},
	{IW_SORT_PATH, IDS_FILEPATH, NULL},
	{IW_SORT_MODIFIED_TIME, IDS_FILEMODIFIED_TIME, NULL},
	{IW_SORT_CREATED_TIME, IDS_FILECREATED_TIME, NULL},
	{IW_SORT_WIDTH, IDS_WIDTH, NULL},
	{IW_SORT_HEIGHT, IDS_HEIGHT, NULL},
	{IW_SORT_DEPTH, IDS_DEPTH, NULL},
	{IW_SORT_DATE_TAKEN, 0, L"Date Taken"},
};

typedef struct iw_sort_dialog
{
	iw_sort_key key;
	bool ascending;
} iw_sort_dialog;

static INT_PTR CALLBACK iw_sort_proc(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
	iw_sort_dialog* state = (iw_sort_dialog*)GetWindowLongPtrW(dialog, DWLP_USER);

	switch (message)
	{
	case WM_INITDIALOG:
	{
		state = (iw_sort_dialog*)lparam;
		SetWindowLongPtrW(dialog, DWLP_USER, (LONG_PTR)state);
		iw_dlg_center(dialog, GetWindow(dialog, GW_OWNER));

		const HWND combo = GetDlgItem(dialog, IDC_SORT);
		for (size_t i = 0; i < sizeof iw_sort_entries / sizeof iw_sort_entries[0]; ++i)
		{
			const iw_sort_entry* entry = &iw_sort_entries[i];
			wchar_t text[128];
			const wchar_t* name = entry->literal;
			if (entry->string_id != 0)
			{
				LoadStringW(app.ui.instance, entry->string_id, text, (int)(sizeof text / sizeof text[0]));
				name = text;
			}
			const LRESULT index = SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)name);
			if (index != CB_ERR) SendMessageW(combo, CB_SETITEMDATA, (WPARAM)index, (LPARAM)entry->key);
		}

		/* The entry for the current key is selected; a key the list does not have selects the first. */
		const int count = (int)SendMessageW(combo, CB_GETCOUNT, 0, 0);
		int select = 0;
		for (int i = 0; i < count; ++i)
		{
			if (SendMessageW(combo, CB_GETITEMDATA, (WPARAM)i, 0) == (LRESULT)state->key)
			{
				select = i;
				break;
			}
		}
		SendMessageW(combo, CB_SETCURSEL, (WPARAM)select, 0);
		CheckDlgButton(dialog, IDC_ASCENDING, state->ascending ? BST_CHECKED : BST_UNCHECKED);
		return TRUE;
	}

	case WM_COMMAND:
		if (LOWORD(wparam) == IDOK && state != NULL)
		{
			const LRESULT n = SendMessageW(GetDlgItem(dialog, IDC_SORT), CB_GETCURSEL, 0, 0);
			if (n != CB_ERR)
			{
				state->key = (iw_sort_key)SendMessageW(GetDlgItem(dialog, IDC_SORT), CB_GETITEMDATA, (WPARAM)n, 0);
			}
			state->ascending = BST_CHECKED == IsDlgButtonChecked(dialog, IDC_ASCENDING);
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

static bool iw_dlg_sort(HWND owner, iw_sort_key* key, bool* ascending)
{
	iw_sort_dialog state;
	state.key = *key;
	state.ascending = *ascending;
	const INT_PTR answer = DialogBoxParamW(app.ui.instance, MAKEINTRESOURCEW(IDD_SORT), owner, iw_sort_proc,
	                                       (LPARAM)&state);
	if (answer != IDOK) return false;
	*key = state.key;
	*ascending = state.ascending;
	return true;
}

void iw_dlg_arrange_more(HWND owner)
{
	iw_lock_enter(&app.folder.lock);
	iw_sort_key key = (iw_sort_key)app.folder.sort_key;
	bool ascending = app.folder.ascending;
	iw_lock_leave(&app.folder.lock);

	if (iw_dlg_sort(owner, &key, &ascending)) iw_folder_set_sort(&app.folder, key, ascending);
}
