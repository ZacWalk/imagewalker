/* ImageWalker 2.0, 2.2 and 2.3 in C: the metadata properties the lists of the options and the print panel hold, and the Add Property
   dialog (ViewDialogs.h's CPropertyAddDlg, IDD_PROPERTY_ADD; CPropertyListEditor and CPropertyDlgImpl).

   The numbers are the ones the settings file stores (ViewModelItems.h's property enumeration), and the order and titles are
   App.cpp's BuildMetaDataTypes. The combo of the dialog sorts its entries by name (CBS_SORT), as the legacy's did. A list
   keeps each entry's number as its item data; Add appends, Remove deletes the selection, and Up and Down move the selected
   entry one place. The lists are plain list views: their image list (the property icons) is not set in this build. */

#include "iw_dlg.h"

#include "iw_app.h"

#include "resource.h"

#include <commctrl.h>
#include <windows.h>

/* The number each metadata type has in the settings file, its string-table title (or the literal the legacy wrote), in the
   legacy's order. Property numbers: Name 0, Type 1, Size 2, ModifiedDate 3, CreatedDate 4, Path 5, ModifiedTime 6,
   CreatedTime 7, Width 8, Height 9, Depth 10, Title 11, Aperture 12, IsoSpeed 13, WhiteBalance 14, ExposureTime 15,
   FocalLength 16, DateTaken 17, Description 18, ObjectName 19. */
typedef struct iw_metadata_entry
{
	uint32_t id;
	uint32_t string_id; /* the title in the string table, or 0 when literal is used */
	const wchar_t* literal;
} iw_metadata_entry;

static const iw_metadata_entry iw_metadata_entries[] = {
	{0, IDS_FILENAME, NULL},
	{1, IDS_FILETYPE, NULL},
	{2, IDS_FILESIZE, NULL},
	{3, IDS_FILEMODIFIED, NULL},
	{4, IDS_FILECREATED, NULL},
	{5, IDS_FILEPATH, NULL},
	{6, IDS_FILEMODIFIED_TIME, NULL},
	{7, IDS_FILECREATED_TIME, NULL},
	{8, IDS_WIDTH, NULL},
	{9, IDS_HEIGHT, NULL},
	{10, IDS_DEPTH, NULL},
	{11, IDS_TITLE, NULL},
	{19, 0, L"Object Name"},
	{12, 0, L"Aperture"},
	{13, 0, L"Iso Speed"},
	{14, 0, L"White Balance"},
	{15, 0, L"Exposure Time"},
	{16, 0, L"Focal Length"},
	{17, 0, L"Date Taken"},
	{18, 0, L"Description"},
};

#define IW_METADATA_ENTRY_COUNT (sizeof iw_metadata_entries / sizeof iw_metadata_entries[0])

size_t iw_dlg_metadata_types(iw_arena* a, iw_metadata_type* out, size_t cap)
{
	size_t count = 0;
	for (size_t i = 0; i < IW_METADATA_ENTRY_COUNT && count < cap; ++i)
	{
		const iw_metadata_entry* entry = &iw_metadata_entries[i];
		out[count].id = entry->id;
		out[count].title = entry->string_id != 0 ? iw_dlg_string(a, entry->string_id)
		                                         : iw_arena_wstring(a, iw_wstring_cstr(entry->literal));
		++count;
	}
	return count;
}

static iw_wstring iw_property_title(const iw_metadata_type* types, size_t count, uint32_t id)
{
	for (size_t i = 0; i < count; ++i)
	{
		if (types[i].id == id) return types[i].title;
	}
	return (iw_wstring){L"", 0};
}

/* Inserts an entry at position: its title and its number. */
static void iw_property_insert(HWND list, const iw_metadata_type* types, size_t count, uint32_t id, int position)
{
	const iw_wstring title = iw_property_title(types, count, id);
	LVITEMW item;
	memset(&item, 0, sizeof item);
	item.mask = LVIF_TEXT | LVIF_PARAM;
	item.iItem = position;
	item.iSubItem = 0;
	item.pszText = (wchar_t*)title.p; /* the list copies the text */
	item.lParam = (LPARAM)id;
	SendMessageW(list, LVM_INSERTITEMW, 0, (LPARAM)&item);
}

void iw_dlg_property_list_fill(HWND list, const iw_metadata_type* types, size_t count, const uint32_t* values,
                               size_t value_count)
{
	SendMessageW(list, LVM_DELETEALLITEMS, 0, 0);
	for (size_t i = 0; i < value_count; ++i)
	{
		iw_property_insert(list, types, count, values[i], (int)i);
	}
}

size_t iw_dlg_property_list_read(HWND list, uint32_t* values, size_t cap)
{
	const int n = (int)SendMessageW(list, LVM_GETITEMCOUNT, 0, 0);
	size_t written = 0;
	for (int i = 0; i < n && written < cap; ++i)
	{
		LVITEMW item;
		memset(&item, 0, sizeof item);
		item.mask = LVIF_PARAM;
		item.iItem = i;
		if (SendMessageW(list, LVM_GETITEMW, 0, (LPARAM)&item))
		{
			values[written++] = (uint32_t)item.lParam;
		}
	}
	return written;
}

void iw_dlg_property_list_remove(HWND list)
{
	int n;
	while ((n = (int)SendMessageW(list, LVM_GETNEXTITEM, (WPARAM)-1, MAKELPARAM(LVNI_SELECTED, 0))) != -1)
	{
		SendMessageW(list, LVM_DELETEITEM, (WPARAM)n, 0);
	}
}

void iw_dlg_property_list_move(HWND list, int step)
{
	const int n = (int)SendMessageW(list, LVM_GETSELECTIONMARK, 0, 0);
	const int to = n + step;
	const int count = (int)SendMessageW(list, LVM_GETITEMCOUNT, 0, 0);
	if (n < 0 || to < 0 || to >= count) return;

	/* The entry keeps its text and its number: both are read, the entry is deleted, and both are inserted at the new place. */
	wchar_t text[256];
	LVITEMW item;
	memset(&item, 0, sizeof item);
	item.mask = LVIF_TEXT | LVIF_PARAM;
	item.iItem = n;
	item.pszText = text;
	item.cchTextMax = (int)(sizeof text / sizeof text[0]);
	if (!SendMessageW(list, LVM_GETITEMW, 0, (LPARAM)&item)) return;

	SendMessageW(list, LVM_DELETEITEM, (WPARAM)n, 0);
	LVITEMW copy;
	memset(&copy, 0, sizeof copy);
	copy.mask = LVIF_TEXT | LVIF_PARAM;
	copy.iItem = to;
	copy.pszText = text;
	copy.lParam = item.lParam;
	SendMessageW(list, LVM_INSERTITEMW, 0, (LPARAM)&copy);
	ListView_SetItemState(list, to, LVIS_FOCUSED | LVIS_SELECTED, 0x000F);
	SendMessageW(list, LVM_SETSELECTIONMARK, 0, (LPARAM)to);
}

void iw_dlg_property_list_add(HWND owner, HWND list, const iw_metadata_type* types, size_t count, uint32_t* last)
{
	uint32_t chosen = *last;
	if (!iw_dlg_property_add(owner, &chosen)) return;
	*last = chosen;
	const int position = (int)SendMessageW(list, LVM_GETITEMCOUNT, 0, 0);
	iw_property_insert(list, types, count, chosen, position);
}

/* ---- The Add Property dialog ---------------------------------------------------------------------------------------- */

typedef struct iw_property_dialog
{
	const iw_metadata_type* types;
	size_t count;
	uint32_t property;
} iw_property_dialog;

static INT_PTR CALLBACK iw_property_proc(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
	iw_property_dialog* state = (iw_property_dialog*)GetWindowLongPtrW(dialog, DWLP_USER);

	switch (message)
	{
	case WM_INITDIALOG:
	{
		state = (iw_property_dialog*)lparam;
		SetWindowLongPtrW(dialog, DWLP_USER, (LONG_PTR)state);
		iw_dlg_center(dialog, GetWindow(dialog, GW_OWNER));

		const HWND combo = GetDlgItem(dialog, IDC_PROPERTY);
		for (size_t i = 0; i < state->count; ++i)
		{
			const LRESULT index = SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)state->types[i].title.p);
			if (index != CB_ERR) SendMessageW(combo, CB_SETITEMDATA, (WPARAM)index, (LPARAM)state->types[i].id);
		}

		const int n = (int)SendMessageW(combo, CB_GETCOUNT, 0, 0);
		int select = 0;
		for (int i = 0; i < n; ++i)
		{
			if (SendMessageW(combo, CB_GETITEMDATA, (WPARAM)i, 0) == (LRESULT)state->property)
			{
				select = i;
				break;
			}
		}
		SendMessageW(combo, CB_SETCURSEL, (WPARAM)select, 0);
		return TRUE;
	}

	case WM_COMMAND:
		if (LOWORD(wparam) == IDOK && state != NULL)
		{
			const HWND combo = GetDlgItem(dialog, IDC_PROPERTY);
			const LRESULT n = SendMessageW(combo, CB_GETCURSEL, 0, 0);
			if (n != CB_ERR) state->property = (uint32_t)SendMessageW(combo, CB_GETITEMDATA, (WPARAM)n, 0);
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

bool iw_dlg_property_add(HWND owner, uint32_t* property)
{
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	iw_metadata_type types[IW_METADATA_ENTRY_COUNT];
	const size_t count = iw_dlg_metadata_types(&a, types, IW_METADATA_ENTRY_COUNT);

	iw_property_dialog state;
	state.types = types;
	state.count = count;
	state.property = *property;
	const INT_PTR answer = DialogBoxParamW(app.ui.instance, MAKEINTRESOURCEW(IDD_PROPERTY_ADD), owner, iw_property_proc,
	                                       (LPARAM)&state);
	iw_arena_free(&a);

	if (answer != IDOK) return false;
	*property = state.property;
	return true;
}
