/* ImageWalker 2.0, 2.2 and 2.3 in C: the fields of the Resize Images tool's options page (WP10).

   The page is IDD_TOOL_RESIZE. Its fields are the legacy's CResizeFields: the width and the height (their presets, the
   screen size and the current value), keep aspect, only shrink, the unit (pixels, inches or centimetres), the resolution,
   enabled for the measured units only, and the resampling filter. Each field writes the tool's settings as the user changes
   it. The unit conversions are the legacy's (Imaging.h's InchToMeter, MeterToInch, CMToMeter and MeterToCM), so changing the
   unit keeps the printed size. The tool has no picture here, so the aspect ratio is not recomputed; the run takes it from
   each picture (iw_tool_resize.c). */

#include "iw_app.h"
#include "iw_dlg.h"

#include "resource.h"

#include <string.h>

/* The panel's own writes to its controls: while set, their change messages are not read back into the settings. */
static bool s_setting;

static const wchar_t* const iw_resize_filters[IW_FILTER_COUNT] = {L"Optimised",       L"Box Point",    L"Box Large",
                                                                  L"Box Small",       L"Triangle",     L"Hermite",
                                                                  L"Hanning",         L"Hamming",      L"Blackman",
                                                                  L"Gaussian",        L"Quadratic",    L"Cubic",
                                                                  L"Catrom",          L"Mitchell",     L"Lanczos",
                                                                  L"Blackman Bessel", L"Blackman Sinc"};

static uint32_t iw_resize_inch_to_meter(uint32_t n)
{
	return (n * 3937u) / 100u;
}

static uint32_t iw_resize_meter_to_inch(uint32_t n)
{
	return (uint32_t)iw_mul_div((int32_t)n, 100, 3937);
}

static uint32_t iw_resize_cm_to_meter(uint32_t n)
{
	return n * 100u;
}

static uint32_t iw_resize_meter_to_cm(uint32_t n)
{
	return (uint32_t)iw_mul_div((int32_t)n, 100, 10000);
}

static uint32_t iw_resize_read_number(HWND dialog, int id)
{
	wchar_t text[64];

	GetDlgItemTextW(dialog, id, text, (int)(sizeof text / sizeof text[0]));
	return (uint32_t)iw_parse_long(iw_wstring_cstr(text));
}

static void iw_resize_set_number(HWND dialog, int id, uint32_t value)
{
	SetDlgItemInt(dialog, id, (UINT)value, TRUE);
}

static void iw_resize_set_string(HWND dialog, int id, uint32_t string_id)
{
	iw_arena a;

	iw_arena_init_growable(&a, 256);
	iw_dlg_set_item_text(dialog, id, iw_dlg_string(&a, string_id));
	iw_arena_free(&a);
}

static void iw_resize_add_string(HWND combo, uint32_t string_id)
{
	iw_arena a;
	iw_wstring text;

	iw_arena_init_growable(&a, 256);
	text = iw_dlg_string(&a, string_id);
	SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)text.p);
	iw_arena_free(&a);
}

/* The index of value in a sorted combo, after adding it when the combo does not hold it (the legacy's SetItem). */
static int32_t iw_resize_item(HWND combo, int32_t value)
{
	wchar_t text[16];
	iw_wbuf b = iw_wbuf_make((iw_wslice){text, sizeof text / sizeof text[0]});
	iw_wstring s;
	LRESULT found;

	iw_wbuf_add_u64(&b, (uint64_t)value);
	s = iw_wbuf_text(&b);
	found = SendMessageW(combo, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)s.p);
	if (found != CB_ERR) return (int32_t)found;
	return (int32_t)SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)s.p);
}

/* The legacy's SetItems: every value of the list, ended by -1, then the current value, which is the one selected. */
static void iw_resize_fill_sizes(HWND combo, const int32_t* values, int32_t current)
{
	size_t i;

	for (i = 0; values[i] != -1; ++i) iw_resize_item(combo, values[i]);
	SendMessageW(combo, CB_SETCURSEL, (WPARAM)iw_resize_item(combo, current), 0);
}

static void iw_resize_update_resolution(HWND dialog, const iw_resize_tool* t)
{
	const bool measured = t->type >= 1;

	EnableWindow(GetDlgItem(dialog, IDC_CX), measured);
	EnableWindow(GetDlgItem(dialog, IDC_CY), measured);
	iw_resize_set_string(dialog, IDC_RES_LBL, t->type == 1 ? IDS_PIXELS_PER_INCH : IDS_PIXELS_PER_CM);
}

/* The legacy's OnChangeResolution: the sizes keep their printed size when the unit changes from old_type to new_type. */
static void iw_resize_change_resolution(HWND dialog, iw_resize_tool* t, int32_t new_type, int32_t old_type)
{
	uint32_t cx = iw_resize_read_number(dialog, IDC_CX);
	uint32_t cy = iw_resize_read_number(dialog, IDC_CY);
	uint32_t width = iw_resize_read_number(dialog, IDC_WIDTH);
	uint32_t height = iw_resize_read_number(dialog, IDC_HEIGHT);
	int32_t divisor_x;
	int32_t divisor_y;

	/* The resolution fields are free text and can be empty; substituting a value would resize the picture to its inches. */
	if (cx == 0 || cy == 0) return;

	if (old_type != 0)
	{
		width *= cx;
		height *= cy;
	}
	if (old_type == 1)
	{
		cx = iw_resize_inch_to_meter(cx);
		cy = iw_resize_inch_to_meter(cy);
	}
	else
	{
		cx = iw_resize_cm_to_meter(cx);
		cy = iw_resize_cm_to_meter(cy);
	}
	t->x_pels_per_meter = cx;
	t->y_pels_per_meter = cy;

	if (new_type == 1)
	{
		cx = iw_resize_meter_to_inch(cx);
		cy = iw_resize_meter_to_inch(cy);
	}
	else
	{
		cx = iw_resize_meter_to_cm(cx);
		cy = iw_resize_meter_to_cm(cy);
	}
	if (new_type != 0)
	{
		divisor_x = (int32_t)cx < 1 ? 1 : (int32_t)cx;
		divisor_y = (int32_t)cy < 1 ? 1 : (int32_t)cy;
		width /= (uint32_t)divisor_x;
		height /= (uint32_t)divisor_y;
	}

	s_setting = true;
	iw_resize_set_number(dialog, IDC_CX, cx);
	iw_resize_set_number(dialog, IDC_CY, cy);
	iw_resize_set_number(dialog, IDC_WIDTH, width);
	iw_resize_set_number(dialog, IDC_HEIGHT, height);
	s_setting = false;

	t->width = (int32_t)width;
	t->height = (int32_t)height;
}

static void iw_resize_init(HWND dialog, iw_resize_tool* t)
{
	const int32_t widths[] = {320, 640, 800, 1024, 1280, 1600, 2048, GetSystemMetrics(SM_CXFULLSCREEN), 0, -1};
	const int32_t heights[] = {320, 640, 800, 1024, 1280, 1600, 2048, GetSystemMetrics(SM_CYFULLSCREEN), 0, -1};
	const uint32_t x = t->type == 1 ? iw_resize_meter_to_inch(t->x_pels_per_meter)
	                                : iw_resize_meter_to_cm(t->x_pels_per_meter);
	const uint32_t y = t->type == 1 ? iw_resize_meter_to_inch(t->y_pels_per_meter)
	                                : iw_resize_meter_to_cm(t->y_pels_per_meter);
	HWND combo;
	size_t i;

	s_setting = true;
	iw_resize_fill_sizes(GetDlgItem(dialog, IDC_WIDTH), widths, t->width);
	iw_resize_fill_sizes(GetDlgItem(dialog, IDC_HEIGHT), heights, t->height);

	combo = GetDlgItem(dialog, IDC_TYPE);
	iw_resize_add_string(combo, IDS_PIXELS);
	iw_resize_add_string(combo, IDS_INCHES);
	iw_resize_add_string(combo, IDS_CENTIMETERS);
	SendMessageW(combo, CB_SETCURSEL, (WPARAM)t->type, 0);

	combo = GetDlgItem(dialog, IDC_FILTER);
	for (i = 0; i < IW_FILTER_COUNT; ++i) SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)iw_resize_filters[i]);
	SendMessageW(combo, CB_SETCURSEL, (WPARAM)t->filter, 0);

	CheckDlgButton(dialog, IDC_KEEP_ASPECT, t->keep_aspect ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(dialog, IDC_SCALE_DOWN, t->scale_down ? BST_CHECKED : BST_UNCHECKED);
	iw_resize_set_number(dialog, IDC_CX, x);
	iw_resize_set_number(dialog, IDC_CY, y);
	iw_resize_update_resolution(dialog, t);
	s_setting = false;
}

static void iw_resize_size_changed(HWND dialog, int id, int32_t* value)
{
	if (!s_setting) *value = (int32_t)iw_resize_read_number(dialog, id);
}

static void iw_resize_resolution_edited(HWND dialog, iw_resize_tool* t)
{
	const uint32_t x = iw_resize_read_number(dialog, IDC_CX);
	const uint32_t y = iw_resize_read_number(dialog, IDC_CY);

	if (t->type == 1)
	{
		t->x_pels_per_meter = iw_resize_inch_to_meter(x);
		t->y_pels_per_meter = iw_resize_inch_to_meter(y);
	}
	else
	{
		t->x_pels_per_meter = iw_resize_cm_to_meter(x);
		t->y_pels_per_meter = iw_resize_cm_to_meter(y);
	}
}

static void iw_resize_type_changed(HWND dialog, iw_resize_tool* t)
{
	const LRESULT selected = SendDlgItemMessageW(dialog, IDC_TYPE, CB_GETCURSEL, 0, 0);

	if (selected == CB_ERR) return;
	iw_resize_change_resolution(dialog, t, (int32_t)selected, t->type);
	t->type = (int32_t)selected;
	iw_resize_update_resolution(dialog, t);
}

static void iw_resize_command(HWND dialog, iw_resize_tool* t, WORD id, WORD code)
{
	switch (id)
	{
	case IDC_WIDTH:
		if (code == CBN_SELCHANGE || code == CBN_EDITCHANGE) iw_resize_size_changed(dialog, IDC_WIDTH, &t->width);
		break;
	case IDC_HEIGHT:
		if (code == CBN_SELCHANGE || code == CBN_EDITCHANGE) iw_resize_size_changed(dialog, IDC_HEIGHT, &t->height);
		break;
	case IDC_KEEP_ASPECT: t->keep_aspect = IsDlgButtonChecked(dialog, IDC_KEEP_ASPECT) == BST_CHECKED; break;
	case IDC_SCALE_DOWN: t->scale_down = IsDlgButtonChecked(dialog, IDC_SCALE_DOWN) == BST_CHECKED; break;
	case IDC_CX:
	case IDC_CY:
		if (code == EN_CHANGE) iw_resize_resolution_edited(dialog, t);
		break;
	case IDC_TYPE:
		if (code == CBN_SELCHANGE) iw_resize_type_changed(dialog, t);
		break;
	case IDC_FILTER:
		if (code == CBN_SELCHANGE)
		{
			const LRESULT selected = SendDlgItemMessageW(dialog, IDC_FILTER, CB_GETCURSEL, 0, 0);
			if (selected != CB_ERR) t->filter = (int32_t)selected;
		}
		break;
	}
}

static INT_PTR CALLBACK iw_resize_proc(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
	iw_resize_tool* t = (iw_resize_tool*)GetWindowLongPtrW(dialog, GWLP_USERDATA);

	switch (message)
	{
	case WM_INITDIALOG:
		t = (iw_resize_tool*)lparam;
		SetWindowLongPtrW(dialog, GWLP_USERDATA, (LONG_PTR)t);
		iw_resize_init(dialog, t);
		return TRUE;
	case WM_COMMAND:
		if (t != NULL && !s_setting)
		{
			iw_resize_command(dialog, t, LOWORD(wparam), HIWORD(wparam));
			return TRUE;
		}
		return FALSE;
	}
	return FALSE;
}

HWND iw_dlg_resize_panel_create(HWND parent, iw_resize_tool* settings)
{
	return CreateDialogParamW(app.ui.instance, MAKEINTRESOURCEW(IDD_TOOL_RESIZE), parent, iw_resize_proc,
	                          (LPARAM)settings);
}
