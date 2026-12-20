/* ImageWalker 2.0, 2.2 and 2.3 in C: the search panel (ViewSearchDlg.h's CSearchPanelDlg, IDD_SEARCH_PANEL), the left pane of the
   search mode (the side_search attach entry).

   The panel is a child of the content host. Its controls are placed by Layout, which follows the legacy's rules (pad 6, the row
   heights from the dialog font, indent 14, the half rows of the two button rows). A search copies the controls to the settings
   (Settings\Search) and starts the folder's search with the spec they make; an empty text and no criteria still searches, as the
   legacy's buttons do. Stop and Refresh act on the folder. Escape, Enter and Tab are the dialog's own, through the key filter
   the frame asks before its ladder (side_filter). */

#include "iw_dlg.h"

#include "iw_app.h"
#include "iw_folder.h"
#include "iw_search.h"
#include "iw_sys.h"
#include "iw_ui.h"

#include "resource.h"

#include <windows.h>

#define IW_SEARCH_PAD 6
#define IW_SEARCH_INDENT 14
#define IW_SEARCH_MONTHS 12

/* The panel's window, kept here: one panel exists per run. */
static HWND iw_search_panel;

static int32_t iw_search_text_width(HWND panel, HWND control)
{
	wchar_t text[256];
	const int n = GetWindowTextW(control, text, (int)(sizeof text / sizeof text[0]));
	HDC dc = GetDC(panel);
	HFONT font = (HFONT)SendMessageW(panel, WM_GETFONT, 0, 0);
	HFONT old = (HFONT)SelectObject(dc, font);
	SIZE size = {0, 0};
	GetTextExtentPoint32W(dc, text, n, &size);
	SelectObject(dc, old);
	ReleaseDC(panel, dc);
	return (int32_t)size.cx;
}

static int32_t iw_search_text_height(HWND panel)
{
	HDC dc = GetDC(panel);
	HFONT font = (HFONT)SendMessageW(panel, WM_GETFONT, 0, 0);
	HFONT old = (HFONT)SelectObject(dc, font);
	TEXTMETRICW tm;
	GetTextMetricsW(dc, &tm);
	SelectObject(dc, old);
	ReleaseDC(panel, dc);
	return (int32_t)tm.tmHeight;
}

static void iw_search_place(HWND panel, int id, int32_t x, int32_t y, int32_t cx, int32_t cy)
{
	const HWND control = GetDlgItem(panel, id);
	if (control != NULL) MoveWindow(control, x, y, cx, cy, TRUE);
}

/* Places every control for a panel cx wide, and returns the height the rows take. The rules are the legacy's Layout. */
static int32_t iw_search_layout(HWND panel, int32_t cx)
{
	const int32_t text = iw_search_text_height(panel);
	const int32_t row = text + 8 > 22 ? text + 8 : 22;
	const int32_t button = text + 10 > 24 ? text + 10 : 24;
	const int32_t check = text + 2 > 14 ? text + 2 : 14;
	const int32_t left = IW_SEARCH_PAD;
	const int32_t width = (cx - IW_SEARCH_PAD * 2) > 80 ? cx - IW_SEARCH_PAD * 2 : 80;
	const int32_t indent = IW_SEARCH_INDENT;
	int32_t y = IW_SEARCH_PAD;

	/* The prompt is a row of its own. The text and the Advanced button share the next. */
	iw_search_place(panel, IDC_SEARCH_TITLE_TEXT, left, y, width, text);
	y += text + IW_SEARCH_PAD;
	int32_t cx_adv = iw_search_text_width(panel, GetDlgItem(panel, IDC_SEARCH_ADV)) + 16;
	if (cx_adv < 24) cx_adv = 24;
	iw_search_place(panel, IDC_SEARCH_TEXT, left, y, width - cx_adv - IW_SEARCH_PAD, row);
	iw_search_place(panel, IDC_SEARCH_ADV, left + width - cx_adv, y, cx_adv, row);
	y += row + IW_SEARCH_PAD;

	iw_search_place(panel, IDC_SEARCH_ONLYSHOWIMAGES, left, y, width, check);
	y += check + 4;

	/* Size: its check box, then the at-least or at-most choice and the kilobytes. */
	iw_search_place(panel, IDC_SEARCH_SIZE, left, y, width, check);
	y += check + 4;
	int32_t cx_kb = iw_search_text_width(panel, GetDlgItem(panel, IDC_SEARCH_KB)) + 4;
	if (cx_kb < 16) cx_kb = 16;
	const int32_t cx_row = width - indent;
	const int32_t cx_type = (cx_row - cx_kb - IW_SEARCH_PAD * 2) / 2;
	iw_search_place(panel, IDC_SIZE_TYPE, left + indent, y, cx_type, row + 120);
	iw_search_place(panel, IDC_SIZE_KB, left + indent + cx_type + IW_SEARCH_PAD, y,
	                cx_row - cx_type - cx_kb - IW_SEARCH_PAD * 2, row);
	iw_search_place(panel, IDC_SEARCH_KB, left + width - cx_kb, y, cx_kb, row);
	y += row + IW_SEARCH_PAD;

	/* Modified in the last N days. */
	iw_search_place(panel, IDC_SEARCH_DATE_MODIFIED, left, y, width, check);
	y += check + 4;
	int32_t cx_days = iw_search_text_width(panel, GetDlgItem(panel, IDC_SEARCH_DAYS_LBL)) + 4;
	if (cx_days < 24) cx_days = 24;
	int32_t cx_count = width - indent - cx_days - IW_SEARCH_PAD;
	if (cx_count > 80) cx_count = 80;
	iw_search_place(panel, IDC_SEARCH_DATE_DAY_COUNT, left + indent, y, cx_count, row);
	iw_search_place(panel, IDC_SEARCH_DAYS_LBL, left + indent + cx_count + IW_SEARCH_PAD, y, cx_days, row);
	y += row + IW_SEARCH_PAD;

	/* Taken in a month and year. */
	iw_search_place(panel, IDC_SEARCH_DATE_TAKEN, left, y, width, check);
	y += check + 4;
	const int32_t cx_month = (cx_row - IW_SEARCH_PAD) / 2;
	iw_search_place(panel, IDC_MONTH, left + indent, y, cx_month, row + 160);
	iw_search_place(panel, IDC_YEAR, left + indent + cx_month + IW_SEARCH_PAD, y, cx_row - cx_month - IW_SEARCH_PAD,
	                row + 160);
	y += row + IW_SEARCH_PAD;

	/* The search buttons: the two full rows, then Stop and Refresh side by side. */
	y += IW_SEARCH_PAD;
	iw_search_place(panel, ID_SEARCHCURRENT, left, y, width, button);
	y += button + IW_SEARCH_PAD;
	iw_search_place(panel, ID_SEARCHMYPICS, left, y, width, button);
	y += button + IW_SEARCH_PAD;
	const int32_t half = (width - IW_SEARCH_PAD) / 2;
	iw_search_place(panel, ID_SEARCH_STOP, left, y, half, button);
	iw_search_place(panel, ID_VIEW_REFRESHX, left + half + IW_SEARCH_PAD, y, half, button);
	y += button;
	return y + IW_SEARCH_PAD;
}

/* Copies the panel's controls to the settings and returns the spec they make. The text is copied into the settings' arena. */
static iw_search_spec iw_search_read(HWND panel)
{
	iw_search_spec spec;
	memset(&spec, 0, sizeof spec);

	wchar_t text[512];
	const int n = GetDlgItemTextW(panel, IDC_SEARCH_TEXT, text, (int)(sizeof text / sizeof text[0]));
	app.settings.search.text = iw_arena_wstring(&app.settings.strings, (iw_wstring){text, (size_t)n});
	app.settings.search.only_show_images = IsDlgButtonChecked(panel, IDC_SEARCH_ONLYSHOWIMAGES) == BST_CHECKED;
	app.settings.search.size = IsDlgButtonChecked(panel, IDC_SEARCH_SIZE) == BST_CHECKED;
	app.settings.search.date_modified = IsDlgButtonChecked(panel, IDC_SEARCH_DATE_MODIFIED) == BST_CHECKED;
	app.settings.search.date_taken = IsDlgButtonChecked(panel, IDC_SEARCH_DATE_TAKEN) == BST_CHECKED;

	BOOL translated = FALSE;
	const LRESULT size_option = SendDlgItemMessageW(panel, IDC_SIZE_TYPE, CB_GETCURSEL, 0, 0);
	app.settings.search.size_option = size_option == CB_ERR ? 0 : (int32_t)size_option;
	app.settings.search.size_kb = (int32_t)GetDlgItemInt(panel, IDC_SIZE_KB, &translated, TRUE);
	app.settings.search.number_of_days = (int32_t)GetDlgItemInt(panel, IDC_SEARCH_DATE_DAY_COUNT, &translated, TRUE);
	const LRESULT month = SendDlgItemMessageW(panel, IDC_MONTH, CB_GETCURSEL, 0, 0);
	app.settings.search.month = month == CB_ERR ? 0 : (int32_t)month;
	/* The legacy stores the combo's index as the year, and its spec takes the year's number from the combo's text. */
	const LRESULT year = SendDlgItemMessageW(panel, IDC_YEAR, CB_GETCURSEL, 0, 0);
	app.settings.search.year = year == CB_ERR ? 0 : (int32_t)year;

	spec.text = app.settings.search.text;
	spec.only_images = app.settings.search.only_show_images;
	spec.size_enabled = app.settings.search.size;
	spec.size_option = app.settings.search.size_option;
	spec.size_kb = app.settings.search.size_kb;
	spec.modified_enabled = app.settings.search.date_modified;
	spec.number_of_days = app.settings.search.number_of_days;
	spec.taken_enabled = app.settings.search.date_taken;
	spec.month = app.settings.search.month;
	spec.year = (int32_t)GetDlgItemInt(panel, IDC_YEAR, &translated, TRUE);
	return spec;
}

static void iw_search_run(HWND panel, iw_search_type type)
{
	const iw_search_spec spec = iw_search_read(panel);
	iw_error error;
	memset(&error, 0, sizeof error);
	iw_folder_search_begin(&app.folder, type, &spec, &error);
	iw_frame_update_select_status();
}

static void iw_search_fill(HWND panel)
{
	iw_dlg_set_item_text(panel, IDC_SEARCH_TEXT, app.settings.search.text);
	CheckDlgButton(panel, IDC_SEARCH_ONLYSHOWIMAGES,
	               app.settings.search.only_show_images ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(panel, IDC_SEARCH_SIZE, app.settings.search.size ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(panel, IDC_SEARCH_DATE_MODIFIED, app.settings.search.date_modified ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(panel, IDC_SEARCH_DATE_TAKEN, app.settings.search.date_taken ? BST_CHECKED : BST_UNCHECKED);

	const HWND size_type = GetDlgItem(panel, IDC_SIZE_TYPE);
	SendMessageW(size_type, CB_RESETCONTENT, 0, 0);
	const uint32_t at_least_id = IDS_AT_LEAST;
	const uint32_t at_most_id = IDS_AT_MOST;
	for (int i = 0; i < 2; ++i)
	{
		wchar_t text[64];
		LoadStringW(app.ui.instance, i == 0 ? at_least_id : at_most_id, text, 64);
		SendMessageW(size_type, CB_ADDSTRING, 0, (LPARAM)text);
	}
	SendMessageW(size_type, CB_SETCURSEL, (WPARAM)app.settings.search.size_option, 0);
	SetDlgItemInt(panel, IDC_SIZE_KB, (UINT)app.settings.search.size_kb, FALSE);
	SetDlgItemInt(panel, IDC_SEARCH_DATE_DAY_COUNT, (UINT)app.settings.search.number_of_days, FALSE);

	const HWND month = GetDlgItem(panel, IDC_MONTH);
	static const uint32_t months[IW_SEARCH_MONTHS + 1] = {IDS_ANYMONTH, IDS_JANUARY,   IDS_FEBRUARY, IDS_MARCH,
	                                                      IDS_APRIL,    IDS_MAY,       IDS_JUNE,     IDS_JULY,
	                                                      IDS_AUGUST,   IDS_SEPTEMBER, IDS_OCTOBER,  IDS_NOVEMBER,
	                                                      IDS_DECEMBER};
	for (size_t i = 0; i <= IW_SEARCH_MONTHS; ++i)
	{
		wchar_t text[64];
		LoadStringW(app.ui.instance, months[i], text, 64);
		SendMessageW(month, CB_ADDSTRING, 0, (LPARAM)text);
	}
	SendMessageW(month, CB_SETCURSEL, (WPARAM)app.settings.search.month, 0);

	/* The years run from this year down to nine years before it, each with its number as item data. */
	SYSTEMTIME now;
	GetLocalTime(&now);
	const HWND year = GetDlgItem(panel, IDC_YEAR);
	for (int32_t i = 0; i < 10; ++i)
	{
		wchar_t text[16];
		swprintf_s(text, sizeof text / sizeof text[0], L"%u", (unsigned)(now.wYear - i));
		const LRESULT index = SendMessageW(year, CB_ADDSTRING, 0, (LPARAM)text);
		if (index != CB_ERR) SendMessageW(year, CB_SETITEMDATA, (WPARAM)index, (LPARAM)(now.wYear - i));
	}
	SendMessageW(year, CB_SETCURSEL, (WPARAM)app.settings.search.year, 0);
}

static INT_PTR CALLBACK iw_search_proc(HWND panel, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_INITDIALOG:
		iw_search_fill(panel);
		iw_search_layout(panel, 0);
		return TRUE;

	case WM_SIZE: iw_search_layout(panel, LOWORD(lparam)); return TRUE;

	case WM_COMMAND:
		switch (LOWORD(wparam))
		{
		case ID_SEARCHCURRENT: iw_search_run(panel, IW_SEARCH_CURRENT); return TRUE;
		case ID_SEARCHMYPICS: iw_search_run(panel, IW_SEARCH_MY_PICTURES); return TRUE;
		case ID_SEARCH_STOP:
			if (iw_folder_stop_work(&app.folder)) iw_frame_update_select_status();
			return TRUE;
		case ID_VIEW_REFRESHX:
		{
			iw_error error;
			memset(&error, 0, sizeof error);
			iw_folder_refresh(&app.folder, true, &error);
			return TRUE;
		}
		}
		return FALSE;
	}
	return FALSE;
}

/* The key filter of the panel (the legacy's PreTranslateMessage): the panel's own keys go to the dialog when the focus is in it. */
static bool iw_search_translate(void* ctx, MSG* msg)
{
	(void)ctx;
	const HWND panel = iw_search_panel;
	if (panel == NULL || !IsWindowVisible(panel)) return false;
	const HWND focus = GetFocus();
	if (focus == NULL || (focus != panel && !IsChild(panel, focus))) return false;
	return IsDialogMessageW(panel, msg) != FALSE;
}

iw_status iw_dlg_search_attach(HWND frame)
{
	(void)frame;
	iw_search_panel = CreateDialogParamW(app.ui.instance, MAKEINTRESOURCEW(IDD_SEARCH_PANEL), app.ui.content,
	                                     iw_search_proc, 0);
	if (iw_search_panel == NULL) return IW_FAILED;
	app.ui.side_search = iw_search_panel;
	app.ui.side_filter.fn = iw_search_translate;
	app.ui.side_filter.ctx = NULL;
	return IW_OK;
}
