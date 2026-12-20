/* ImageWalker 2.0, 2.2 and 2.3 in C: the Options dialog (ViewOptionsDlg.h and .cpp, IDD_OPTIONS).

   The dialog edits a copy of the settings it reads. OK writes them: the thumbnail size (each side typed or picked from 80,
   100, 128, 160, 200, 256 and 320, read as a number and clamped to 32 to 512), the ten behaviour check boxes, the annotation
   and column lists (saved as dword lists in the settings' arena), and the format and its options used when a picture is
   saved. Cancel changes nothing. The frame runs its options-changed pass when OK was pressed (iw_dlg_options returns true). */

#include "iw_dlg.h"

#include "iw_app.h"
#include "iw_codec.h"
#include "iw_sys.h"

#include "resource.h"

#include <commctrl.h>
#include <windows.h>

#define IW_OPTIONS_HELP_CONTEXT 131082 /* helpids.h: HELP_VIEW_OPTIONS */
#define IW_OPTIONS_THUMB_MIN 32
#define IW_OPTIONS_THUMB_MAX 512
#define IW_OPTIONS_LIST_CAP 32

/* The check boxes of the Behaviour group, in the order of the template, and the setting each one edits. */
#define IW_OPTIONS_FLAG_COUNT 10

static const int iw_options_flag_ids[IW_OPTIONS_FLAG_COUNT] = {
	IDC_OPTION_FULLSCREEN,     IDC_OPTION_WALKFOLDERS,      IDC_OPTION_SHOWHIDDENFILES,
	IDC_OPTION_SHOWMARKERS,    IDC_OPTION_SHOWDESCRIPTIONS, IDC_OPTION_SHOWTOOLTIPS,
	IDC_OPTION_ZOOMTHUMBNAILS, IDC_OPTION_SHORTDATES,       IDC_OPTION_FADE,
	IDC_OPTION_EXIFAUTOROTATE,
};

/* The setting of a check box: a field of the settings' defaults, which the dialog reads and writes on OK. */
static bool* iw_options_flag(size_t index)
{
	iw_defaults_settings* d = &app.settings.defaults;
	switch (index)
	{
	case 0: return &d->double_click_shows_full_screen;
	case 1: return &d->walk_folders;
	case 2: return &d->hidden;
	case 3: return &d->markers;
	case 4: return &d->show_descriptions;
	case 5: return &d->tool_tips;
	case 6: return &d->zoom_thumbnails;
	case 7: return &d->short_dates;
	case 8: return &d->use_effects;
	case 9: return &d->exif_auto_rotate;
	}
	return NULL;
}

typedef struct iw_options_dialog
{
	iw_arena* arena;
	iw_wstring capture;      /* the saved format's key or extension, the default of the loader list */
	iw_codec_settings codec; /* the dialog's copy of the JPEG settings */
	iw_dlg_loaders loaders;
	iw_metadata_type types[IW_METADATA_TYPE_MAX];
	size_t type_count;
	uint32_t annotation_last; /* the property the Add dialog of the annotations opens on */
	uint32_t column_last;     /* and of the columns */
	bool ok;
} iw_options_dialog;

/* Stores a list of numbers as a dword list in the settings' arena, replacing the old one (the settings are replaced whole on load). */
static void iw_options_store_list(iw_dword_list* list, const uint32_t* values, size_t count)
{
	uint32_t* p = (uint32_t*)iw_arena_array(&app.settings.strings, count, sizeof(uint32_t), _Alignof(uint32_t));
	if (p == NULL && count > 0) return;
	if (count > 0) memcpy(p, values, count * sizeof *p);
	list->p = p;
	list->count = count;
}

/* The legacy's IW::SetItem: the number padded to four characters, found in the list or added to it. Returns its index. */
static int iw_options_size_item(HWND combo, int32_t value)
{
	wchar_t text[16];
	LRESULT found;

	swprintf_s(text, sizeof text / sizeof text[0], L"%4d", value);
	found = SendMessageW(combo, CB_FINDSTRING, (WPARAM)-1, (LPARAM)text);
	if (found != CB_ERR) return (int)found;
	return (int)SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)text);
}

/* The legacy's IW::SetItems: the sizes in order, then the current value, which is the one selected. */
static void iw_options_fill_size(HWND dialog, int id, int32_t value)
{
	static const int32_t sizes[] = {80, 100, 128, 160, 200, 256, 320};
	const HWND combo = GetDlgItem(dialog, id);

	for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; ++i) iw_options_size_item(combo, sizes[i]);
	SendMessageW(combo, CB_SETCURSEL, (WPARAM)iw_options_size_item(combo, value), 0);
}

static INT_PTR CALLBACK iw_options_proc(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
	iw_options_dialog* state = (iw_options_dialog*)GetWindowLongPtrW(dialog, DWLP_USER);

	switch (message)
	{
	case WM_INITDIALOG:
	{
		state = (iw_options_dialog*)lparam;
		SetWindowLongPtrW(dialog, DWLP_USER, (LONG_PTR)state);
		iw_dlg_center(dialog, GetWindow(dialog, GW_OWNER));

		iw_options_fill_size(dialog, IDC_WIDTH, app.settings.defaults.thumb_cx);
		iw_options_fill_size(dialog, IDC_HEIGHT, app.settings.defaults.thumb_cy);

		iw_dlg_loaders_init(&state->loaders, dialog, IDC_COMBOBOXEX, IDC_SETTINGS_HOST, IDC_NO_OPTIONS, &state->codec,
		                    state->capture);

		state->type_count = iw_dlg_metadata_types(state->arena, state->types, IW_METADATA_TYPE_MAX);
		const iw_dword_list* annotations = &app.settings.defaults.view_annotations;
		const iw_dword_list* columns = &app.settings.defaults.view_columns;
		iw_dlg_property_list_fill(GetDlgItem(dialog, IDC_ANNOTATION_LIST), state->types, state->type_count,
		                          annotations->p, annotations->count);
		iw_dlg_property_list_fill(GetDlgItem(dialog, IDC_COLUMN_LIST), state->types, state->type_count, columns->p,
		                          columns->count);

		for (size_t i = 0; i < IW_OPTIONS_FLAG_COUNT; ++i)
		{
			CheckDlgButton(dialog, iw_options_flag_ids[i], *iw_options_flag(i) ? BST_CHECKED : BST_UNCHECKED);
		}
		return TRUE;
	}

	case WM_COMMAND:
	{
		if (state == NULL) return FALSE;
		const UINT id = LOWORD(wparam);
		switch (id)
		{
		case IDOK:
		{
			BOOL translated = FALSE;
			const int cx = (int)GetDlgItemInt(dialog, IDC_WIDTH, &translated, TRUE);
			const int cy = (int)GetDlgItemInt(dialog, IDC_HEIGHT, &translated, TRUE);
			/* Both are drop-downs the user can type into, and a blank or non-numeric entry reads as zero, which is clamped. */
			app.settings.defaults.thumb_cx = cx < IW_OPTIONS_THUMB_MIN
			                                     ? IW_OPTIONS_THUMB_MIN
			                                     : (cx > IW_OPTIONS_THUMB_MAX ? IW_OPTIONS_THUMB_MAX : cx);
			app.settings.defaults.thumb_cy = cy < IW_OPTIONS_THUMB_MIN
			                                     ? IW_OPTIONS_THUMB_MIN
			                                     : (cy > IW_OPTIONS_THUMB_MAX ? IW_OPTIONS_THUMB_MAX : cy);

			for (size_t i = 0; i < IW_OPTIONS_FLAG_COUNT; ++i)
			{
				*iw_options_flag(i) = BST_CHECKED == IsDlgButtonChecked(dialog, iw_options_flag_ids[i]);
			}
			iw_codec_set_auto_rotate(app.settings.defaults.exif_auto_rotate);

			uint32_t values[IW_OPTIONS_LIST_CAP];
			size_t count = iw_dlg_property_list_read(GetDlgItem(dialog, IDC_ANNOTATION_LIST), values,
			                                         IW_OPTIONS_LIST_CAP);
			iw_options_store_list(&app.settings.defaults.view_annotations, values, count);
			count = iw_dlg_property_list_read(GetDlgItem(dialog, IDC_COLUMN_LIST), values, IW_OPTIONS_LIST_CAP);
			iw_options_store_list(&app.settings.defaults.view_columns, values, count);

			/* The format the saved pictures take, and its options. The key names the loader; the list keeps its own copy. */
			app.settings.codec = state->codec;
			const iw_loader* chosen = iw_dlg_loaders_selected(&state->loaders);
			if (chosen != NULL) app.settings.defaults.capture = chosen->key;

			state->ok = true;
			EndDialog(dialog, IDOK);
			return TRUE;
		}

		case IDCANCEL: EndDialog(dialog, IDCANCEL); return TRUE;

		case IDHELP: iw_help_open(dialog, IW_OPTIONS_HELP_CONTEXT); return TRUE;

		case IDC_ANNOTATION_ADD:
			iw_dlg_property_list_add(dialog, GetDlgItem(dialog, IDC_ANNOTATION_LIST), state->types, state->type_count,
			                         &state->annotation_last);
			return TRUE;
		case IDC_ANNOTATION_REMOVE: iw_dlg_property_list_remove(GetDlgItem(dialog, IDC_ANNOTATION_LIST)); return TRUE;
		case IDC_ANNOTATION_MOVE_UP:
			iw_dlg_property_list_move(GetDlgItem(dialog, IDC_ANNOTATION_LIST), -1);
			return TRUE;
		case IDC_ANNOTATION_MOVE_DOWN:
			iw_dlg_property_list_move(GetDlgItem(dialog, IDC_ANNOTATION_LIST), 1);
			return TRUE;

		case IDC_COLUMN_ADD:
			iw_dlg_property_list_add(dialog, GetDlgItem(dialog, IDC_COLUMN_LIST), state->types, state->type_count,
			                         &state->column_last);
			return TRUE;
		case IDC_COLUMN_REMOVE: iw_dlg_property_list_remove(GetDlgItem(dialog, IDC_COLUMN_LIST)); return TRUE;
		case IDC_COLUMN_MOVE_UP: iw_dlg_property_list_move(GetDlgItem(dialog, IDC_COLUMN_LIST), -1); return TRUE;
		case IDC_COLUMN_MOVE_DOWN: iw_dlg_property_list_move(GetDlgItem(dialog, IDC_COLUMN_LIST), 1); return TRUE;

		case IDC_COMBOBOXEX:
			if (HIWORD(wparam) == CBN_SELCHANGE)
			{
				iw_dlg_loaders_changed(&state->loaders);
				return TRUE;
			}
			return FALSE;
		}
		return FALSE;
	}
	}
	return FALSE;
}

bool iw_dlg_options(HWND owner)
{
	iw_arena a;
	iw_arena_init_growable(&a, 0);

	iw_options_dialog state;
	memset(&state, 0, sizeof state);
	state.arena = &a;
	state.capture = iw_arena_wstring(&a, app.settings.defaults.capture);
	state.codec = app.settings.codec;

	DialogBoxParamW(app.ui.instance, MAKEINTRESOURCEW(IDD_OPTIONS), owner, iw_options_proc, (LPARAM)&state);
	iw_arena_free(&a);
	return state.ok;
}
