/* ImageWalker 2.0, 2.2 and 2.3 in C: Save Contact Sheet (ID_FILE_PRINTING_SAVECONTACTSHEET), the tool that lays the folder's
   pictures out as the print view does, a sheet at a time, and saves each sheet as an image file (WP10).

   The options page is IDD_TOOL_OPT_CONTACTSHEET: the sheet's size (its width and height, 320 pixels up to the screen's size, the
   screen's size by default), the file name the sheets take, and the format, with its settings. The sheet is the print layout of
   the contact sheet's own print settings (ContactSheetTool\Options), with no page numbers and no margins, on a bitmap of the
   sheet's size, drawn by the page renderer the print uses (iw_print.c). Each picture is drawn into the current sheet as the run
   reads it, in the order of the folder, and a picture that does not load is reported in its row. A sheet is written as soon as it
   is full; the last, partial sheet is written at the end of the run, unless the run was cancelled. Each sheet is written as
   "<file name> <n>.<ext>", with n counting from 1 and skipping the names that exist, up to 10000. The sheet takes the pictures the
   print view takes: the selection when Print Selected is set. */

#include "iw_app.h"
#include "iw_codec.h"
#include "iw_dlg.h"
#include "iw_file.h"
#include "iw_folder.h"
#include "iw_print.h"
#include "iw_tool.h"
#include "iw_ui.h"

#include "resource.h"

#include <string.h>
#include <wchar.h>

/* The page's list and codec copy, which Start applies, and the run's sheet size, loader and counter. */
static iw_dlg_loaders s_loaders;
static iw_codec_settings s_page_codec;
static int32_t s_sheet_cx;
static int32_t s_sheet_cy;
static bool s_selected;
static const iw_loader* s_loader;
static uint32_t s_count;

/* The run's sheet: its settings, its page geometry, the bitmap it is drawn on and the pictures it holds so far. */
static iw_contact_tool* s_tool;
static iw_print_settings s_sheet_print;
static iw_print_page s_sheet;
static HDC s_sheet_dc;
static HBITMAP s_sheet_bitmap;
static HGDIOBJ s_sheet_old;
static void* s_sheet_bits;
static uint32_t s_filled;
static bool s_ready;
/* Where the folder's item search starts: the run walks the folder in order, so the item it reads next follows the last one. */
static size_t s_cursor;

/* CFilePath::CheckFileName: the name, without its directory, drive and extension, is at most 215 characters long and has none of the
   characters a file name cannot hold. */
#define IW_CONTACT_NAME_MAX 215
static bool iw_contact_name_valid(iw_wstring name)
{
	const wchar_t illegal[] = L"\\/:*?\"<>|";
	size_t start = name.len >= 2 && name.p[1] == L':' ? 2 : 0;
	size_t end = name.len;
	size_t i;

	for (i = start; i < name.len; ++i)
	{
		if (name.p[i] == L'\\' || name.p[i] == L'/') start = i + 1;
	}
	for (i = start; i < name.len; ++i)
	{
		if (name.p[i] == L'.') end = i;
	}
	if (end < start) end = start;
	if (end - start > IW_CONTACT_NAME_MAX) return false;
	for (i = start; i < end; ++i)
	{
		if (wcschr(illegal, name.p[i]) != NULL) return false;
	}
	return true;
}

static const int32_t iw_contact_sizes[] = {320, 640, 800, 1024, 1280, 1600, 2048, -1};

static int32_t iw_contact_combo_index(HWND combo, int32_t value)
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

/* The sizes 320 to 2048 and the screen's size, with the current size added and selected, as the legacy's SetItems does. */
static void iw_contact_fill(HWND combo, int32_t screen, int32_t current)
{
	size_t i;

	for (i = 0; iw_contact_sizes[i] != -1; ++i) iw_contact_combo_index(combo, iw_contact_sizes[i]);
	iw_contact_combo_index(combo, screen);
	SendMessageW(combo, CB_SETCURSEL, (WPARAM)iw_contact_combo_index(combo, current), 0);
}

static INT_PTR CALLBACK iw_contact_page_proc(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
	(void)wparam;
	switch (message)
	{
	case WM_INITDIALOG:
	{
		iw_contact_tool* tool = (iw_contact_tool*)lparam;
		iw_arena a;
		iw_wstring name;

		SetWindowLongPtrW(dialog, GWLP_USERDATA, lparam);
		s_page_codec = tool->codec;
		iw_contact_fill(GetDlgItem(dialog, IDC_WIDTH), GetSystemMetrics(SM_CXFULLSCREEN), s_sheet_cx);
		iw_contact_fill(GetDlgItem(dialog, IDC_HEIGHT), GetSystemMetrics(SM_CYFULLSCREEN), s_sheet_cy);

		iw_arena_init_growable(&a, 256);
		name = tool->template_text.len > 0 ? tool->template_text : iw_dlg_string(&a, IDS_TOOL_CONTACTSHEET_DEFAULTFILE);
		iw_dlg_set_item_text(dialog, IDC_FILE, iw_arena_wstring(&a, name));
		iw_arena_free(&a);

		iw_dlg_loaders_init(&s_loaders, dialog, IDC_COMBOBOXEX, IDC_SETTINGS_HOST, IDC_NO_OPTIONS, &s_page_codec,
		                    tool->loader);
		return TRUE;
	}
	case WM_COMMAND:
		if (LOWORD(wparam) == IDC_COMBOBOXEX && HIWORD(wparam) == CBN_SELCHANGE) iw_dlg_loaders_changed(&s_loaders);
		return FALSE;
	}
	return FALSE;
}

static HWND iw_contact_create_page(HWND parent, void* settings)
{
	return CreateDialogParamW(app.ui.instance, MAKEINTRESOURCEW(IDD_TOOL_OPT_CONTACTSHEET), parent,
	                          iw_contact_page_proc, (LPARAM)settings);
}

/* Start: the size and the file name are checked as the legacy's Apply checks them, and the settings are kept when they pass. */
static bool iw_contact_apply(HWND page, void* settings)
{
	iw_contact_tool* tool = (iw_contact_tool*)settings;
	const iw_loader* loader = iw_dlg_loaders_selected(&s_loaders);
	BOOL cx_ok = FALSE;
	BOOL cy_ok = FALSE;
	const int32_t cx = (int32_t)GetDlgItemInt(page, IDC_WIDTH, &cx_ok, TRUE);
	const int32_t cy = (int32_t)GetDlgItemInt(page, IDC_HEIGHT, &cy_ok, TRUE);
	iw_arena a;
	iw_wstring name;

	iw_arena_init_growable(&a, 256);
	if (!cx_ok || !cy_ok || cx <= 0 || cy <= 0)
	{
		iw_ui_message(page, iw_dlg_string(&a, IDS_FAILEDTO_CREATE_IMAGE), IW_WSTR("ImageWalker"), MB_ICONHAND | MB_OK);
		iw_arena_free(&a);
		return false;
	}
	name = iw_dlg_item_text(&a, page, IDC_FILE);
	if (!iw_contact_name_valid(name))
	{
		const iw_wstring args[1] = {name};

		iw_ui_message(page, iw_dlg_format(&a, iw_dlg_string(&a, IDS_INVALID_FILE), args, 1), IW_WSTR("ImageWalker"),
		              MB_ICONHAND | MB_OK);
		iw_arena_free(&a);
		return false;
	}

	s_sheet_cx = cx;
	s_sheet_cy = cy;
	tool->template_text = iw_arena_wstring(&app.settings.strings, name);
	iw_arena_free(&a);
	if (loader != NULL) tool->loader = loader->key;
	tool->codec = s_page_codec;
	return true;
}

/* The folder's item of a picture the run reads, found by its path. The run walks the folder in order, so the search starts after the
   item it found last. A picture of a subfolder is not in the folder's list: its item is made from the file. */
static void iw_contact_file_item(iw_wstring path, iw_item* item)
{
	WIN32_FILE_ATTRIBUTE_DATA data;

	memset(item, 0, sizeof *item);
	item->name = iw_path_file_name(path);
	item->path = path;
	item->display_name = item->name;
	item->display_path = path;
	item->file_attributes = FILE_ATTRIBUTE_NORMAL;
	if (GetFileAttributesExW(path.p, GetFileExInfoStandard, &data))
	{
		item->file_attributes = data.dwFileAttributes;
		item->size = ((uint64_t)data.nFileSizeHigh << 32) | data.nFileSizeLow;
		item->creation_time = ((uint64_t)data.ftCreationTime.dwHighDateTime << 32) | data.ftCreationTime.dwLowDateTime;
		item->last_write_time = ((uint64_t)data.ftLastWriteTime.dwHighDateTime << 32) |
		                        data.ftLastWriteTime.dwLowDateTime;
	}
}

static void iw_contact_item_of(iw_wstring path, iw_item* item)
{
	const size_t count = iw_folder_count(&app.folder);
	size_t k;

	for (k = 0; count > 0 && k < count; ++k)
	{
		const size_t i = (s_cursor + k) % count;

		if (iw_folder_item(&app.folder, i, item) && iw_wstring_eq(item->path, path))
		{
			s_cursor = i + 1;
			return;
		}
	}
	iw_contact_file_item(path, item);
}

static bool iw_contact_begin(iw_tool_run* run, void* settings)
{
	iw_contact_tool* tool = (iw_contact_tool*)settings;
	HDC screen = GetDC(NULL);
	const int32_t dpi_x = GetDeviceCaps(screen, LOGPIXELSX);
	const int32_t dpi_y = GetDeviceCaps(screen, LOGPIXELSY);
	HDC memory;
	HBITMAP bitmap;
	BITMAPINFO info;
	void* bits = NULL;

	s_loader = iw_loader_find(tool->loader);
	s_count = 1;
	s_cursor = 0;
	s_filled = 0;
	if (s_loader == NULL)
	{
		ReleaseDC(NULL, screen);
		return false;
	}

	/* The sheet has no page numbers and no margins: it is the whole bitmap, as the legacy's contact sheet lays it out. */
	s_sheet_print = tool->print;
	s_sheet_print.show_page_numbers = false;
	s_sheet_print.margin.left = 0;
	s_sheet_print.margin.top = 0;
	s_sheet_print.margin.right = 0;
	s_sheet_print.margin.bottom = 0;

	memory = CreateCompatibleDC(screen);
	memset(&info, 0, sizeof info);
	info.bmiHeader.biSize = sizeof info.bmiHeader;
	info.bmiHeader.biWidth = s_sheet_cx;
	info.bmiHeader.biHeight = s_sheet_cy;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	info.bmiHeader.biCompression = BI_RGB;
	bitmap = memory != NULL ? CreateDIBSection(memory, &info, DIB_RGB_COLORS, &bits, NULL, 0) : NULL;
	ReleaseDC(NULL, screen);
	if (bitmap == NULL || bits == NULL)
	{
		if (bitmap != NULL) DeleteObject(bitmap);
		if (memory != NULL) DeleteDC(memory);
		iw_ui_message(run->dialog, iw_dlg_string(&run->scratch, IDS_FAILEDTO_CREATE_IMAGE), IW_WSTR("ImageWalker"),
		              MB_ICONHAND | MB_OK);
		return false;
	}
	if (!iw_print_page_begin(&s_sheet, &s_sheet_print, s_sheet_cx, s_sheet_cy, dpi_x, dpi_y, s_selected))
	{
		DeleteObject(bitmap);
		DeleteDC(memory);
		iw_ui_message(run->dialog, iw_dlg_string(&run->scratch, IDS_FAILEDTO_CREATE_IMAGE), IW_WSTR("ImageWalker"),
		              MB_ICONHAND | MB_OK);
		return false;
	}

	s_tool = tool;
	s_sheet_dc = memory;
	s_sheet_bitmap = bitmap;
	s_sheet_old = SelectObject(memory, bitmap);
	s_sheet_bits = bits;
	s_ready = true;
	return true;
}

/* Writes the sheet in the bitmap under the next free "<file name> <n>.<ext>" of the folder; the counter runs on from sheet to sheet. The
   bitmap's rows are bottom-up, as the rows of an iw_page are, so its bits are the page's own. */
static void iw_contact_save(iw_tool_run* run, const iw_contact_tool* tool, const iw_image* image, iw_wstring folder)
{
	const iw_arena_mark mark = iw_arena_save(&run->scratch);
	const iw_wstring extension = s_loader->extension_default;
	const size_t cap = tool->template_text.len + extension.len + 32;
	iw_wstring target = iw_wstring_cstr(L"");
	bool found = false;
	iw_error error;
	iw_file_temp temp;
	iw_status status;

	for (; s_count < 10000 && !found; ++s_count)
	{
		wchar_t* buffer = (wchar_t*)iw_arena_array(&run->scratch, cap, sizeof(wchar_t), sizeof(wchar_t));
		iw_wbuf b = iw_wbuf_make((iw_wslice){buffer, cap});

		iw_wbuf_add(&b, tool->template_text);
		iw_wbuf_add(&b, IW_WSTR(" "));
		iw_wbuf_add_u64(&b, s_count);
		iw_wbuf_add(&b, IW_WSTR("."));
		iw_wbuf_add(&b, extension);
		target = iw_path_join(&run->scratch, folder, iw_wbuf_text(&b));
		found = !iw_path_exists(target);
	}

	if (!found || iw_file_temp_create(&temp, target, IW_WSTR(".iw-output-"), false) != IW_OK)
	{
		iw_tool_error(run, iw_dlg_string(&run->scratch, IDS_FAILEDTOSAVEIMAGE));
		iw_arena_restore(&run->scratch, mark);
		return;
	}
	status = iw_save_image(image, s_loader, &tool->codec, &temp, run->progress, &error);
	if (status == IW_OK) status = iw_file_temp_commit(&temp, run->progress);
	else iw_file_temp_abort(&temp);
	if (status != IW_OK && status != IW_CANCELLED)
		iw_tool_error(run, iw_dlg_string(&run->scratch, IDS_FAILEDTOSAVEIMAGE));
	iw_arena_restore(&run->scratch, mark);
}

static void iw_contact_save_sheet(iw_tool_run* run, const iw_contact_tool* tool)
{
	iw_wstring folder;
	iw_image image;
	iw_page page;

	if (!iw_tool_output_folder(run, &run->scratch, &folder))
	{
		iw_tool_error(run, iw_dlg_string(&run->scratch, IDS_FAILEDTOSAVEIMAGE));
		return;
	}

	memset(&page, 0, sizeof page);
	page.format = IW_PF_32;
	page.width = s_sheet_cx;
	page.height = s_sheet_cy;
	page.stride = (uint32_t)s_sheet_cx * 4u;
	page.bits = (uint8_t*)s_sheet_bits;
	page.bits_len = (size_t)page.stride * (size_t)s_sheet_cy;
	page.background = 0xFFFFFFFFu;

	iw_image_init(&image);
	image.width = s_sheet_cx;
	image.height = s_sheet_cy;
	image.original_width = s_sheet_cx;
	image.original_height = s_sheet_cy;
	image.orientation = 1;
	image.x_pels_per_meter = (int32_t)app.settings.defaults.x_pels_per_meter;
	image.y_pels_per_meter = (int32_t)app.settings.defaults.y_pels_per_meter;
	if (iw_image_append_page(&image, &page) == IW_OK)
	{
		iw_contact_save(run, tool, &image, folder);
	}
	else
	{
		iw_tool_error(run, iw_dlg_string(&run->scratch, IDS_FAILEDTOSAVEIMAGE));
	}
	iw_image_free(&image);
}

/* One picture: it is read, and drawn into the next cell of the sheet, whose heading is drawn first when the sheet is empty. A full
   sheet is written at once. A picture that does not load is reported in its row (IDS_FAILEDTOLOAD). */
static void iw_contact_item(iw_tool_run* run, iw_wstring name, iw_wstring path)
{
	iw_image image;
	iw_error error;
	iw_status status;
	iw_item item;

	(void)name;
	if (!s_ready) return;

	iw_image_init(&image);
	status = iw_load_file(path, NULL, run->progress, &image, &error);
	if (status != IW_OK || image.page_count == 0)
	{
		iw_image_free(&image);
		iw_tool_error(run, iw_dlg_string(&run->scratch, IDS_FAILEDTOLOAD));
		return;
	}

	if (s_filled == 0)
	{
		iw_print_page_background(s_sheet_dc, &s_sheet);
		iw_print_page_bands(s_sheet_dc, &s_sheet, 0, s_sheet.pages);
	}
	iw_contact_item_of(path, &item);
	iw_print_page_cell(s_sheet_dc, &s_sheet, s_filled, &item, &image, run->progress);
	iw_image_free(&image);

	s_filled++;
	if (s_filled >= s_sheet.per_page)
	{
		s_filled = 0;
		iw_contact_save_sheet(run, s_tool);
	}
}

/* The last sheet, when it holds a picture, is written unless the run was cancelled (the legacy's OnProcess); the bitmap is then freed. */
static void iw_contact_end(iw_tool_run* run, void* settings)
{
	(void)settings;
	if (!s_ready) return;

	if (s_filled > 0 && !iw_progress_cancelled(&run->progress)) iw_contact_save_sheet(run, s_tool);

	iw_print_page_end(&s_sheet);
	SelectObject(s_sheet_dc, s_sheet_old);
	DeleteObject(s_sheet_bitmap);
	DeleteDC(s_sheet_dc);
	s_sheet_dc = NULL;
	s_sheet_bitmap = NULL;
	s_sheet_old = NULL;
	s_sheet_bits = NULL;
	s_filled = 0;
	s_tool = NULL;
	s_ready = false;
}

void iw_tool_contact_sheet_run(HWND owner, const iw_print_settings* print)
{
	iw_contact_tool* tool = &app.settings.contact_sheet_tool;
	const iw_tool_ops ops = {
		.title_id = IDS_TOOL_CONTACTSHEET_TITLE,
		.completed_id = IDS_TOOL_CONTACTSHEET_COMPLETE,
		.help_id = IW_HELP_PROCESSCATALOGUE,
		.allow_source = false,
		.selection = (print != NULL && print->selected) ? IW_TOOL_SELECTION_SELECTED : IW_TOOL_SELECTION_ALL,
		.default_folder = NULL,
		.target = &tool->target,
		.settings = tool,
		.create_page = iw_contact_create_page,
		.apply_page = iw_contact_apply,
		.begin = iw_contact_begin,
		.end = iw_contact_end,
		.item = iw_contact_item,
	};

	s_selected = print != NULL && print->selected;
	s_sheet_cx = GetSystemMetrics(SM_CXFULLSCREEN);
	s_sheet_cy = GetSystemMetrics(SM_CYFULLSCREEN);
	iw_tool_dialog_run(owner, &ops);
}
