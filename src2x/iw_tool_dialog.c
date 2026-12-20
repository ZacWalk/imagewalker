/* ImageWalker 2.0, 2.2 and 2.3 in C: the batch tool dialog (WP10).

   One dialog per tool, in two modes. Setup shows where the pictures come from (the Files group, unless the tool takes no
   source), the tool's options (its own child dialog in the middle) and where the results go. Start disables all of that where
   it stands and grows the dialog downwards to show the two progress bars, the status lines and a report that fills in as the
   run goes, so the settings the run is using stay on screen beside it. The layout is the legacy's CToolDlg: the template's
   positions are measured at setup, the options page is fitted to its hole, and the readout's height is recorded so the two
   modes move the buttons and the window by it. The run starts from a posted message, so the dialog procedure returns first;
   the progress callbacks pump the messages, so Cancel is answered while it runs. The report has two columns, File and
   Status, takes the application's glyphs, and an error marks its row with the error glyph. */

#include "iw_app.h"
#include "iw_commands.h"
#include "iw_dlg.h"
#include "iw_file.h"
#include "iw_folder.h"
#include "iw_tool.h"
#include "iw_toolbar.h"
#include "iw_ui.h"

#include "resource.h"

#include <commctrl.h>
#include <objbase.h>
#include <shlobj.h>
#include <string.h>

#define IW_TOOL_WM_RUN (WM_APP + 0x210)

/* ImageIndex::OK and ImageIndex::Error (ViewIcons.h), in the command bitmap the toolbars share. */
#define IW_TOOL_IMAGE_OK IW_IMAGE_OK
#define IW_TOOL_IMAGE_ERROR 69

#define IW_TOOL_NAME_CAP 1024

typedef struct iw_tool_dlg
{
	const iw_tool_ops* ops;
	HWND dialog;
	HWND page;
	RECT buttons[3];         /* IDOK, IDCANCEL and IDHELP in client pixels, as the setup mode places them */
	int32_t progress_height; /* the readout's height: the report's bottom less the status line's top */
	int32_t window_height;   /* the window's height with the readout shown */
	iw_arena
		arena; /* the dialog's strings: the output folder and the folders of the walk; freed when the dialog closes */
	iw_tool_run run;
	int32_t rows; /* the rows the report holds */
	bool selected_default;
	bool has_selection;
	bool selected; /* the run takes the selection only */
	bool running;
	bool cancelled;
	bool finished;
} iw_tool_dlg;

static bool iw_tool_is_cancelled(void* ctx)
{
	return ((const iw_tool_dlg*)ctx)->cancelled;
}

/* The percentage of done out of total, rounded as MulDiv rounds (the legacy's MulDiv(step, 100, steps)). */
static int32_t iw_tool_percent(uint64_t done, uint64_t total)
{
	uint64_t value;

	if (total == 0) return 0;
	value = done > total ? total : done;
	return (int32_t)((value * 100u + total / 2u) / total);
}

/* The codec's steps fill the picture's bar, the top one, as the legacy's Progress did. */
static void iw_tool_report_progress(void* ctx, uint32_t done, uint32_t total)
{
	iw_tool_dlg* s = (iw_tool_dlg*)ctx;

	SendDlgItemMessageW(s->dialog, IDC_PROGRESS, PBM_SETPOS, (WPARAM)iw_tool_percent(done, total), 0);
	iw_dlg_pump(s->dialog);
}

static bool iw_tool_is_space(wchar_t c)
{
	return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n';
}

static iw_wstring iw_tool_trim(iw_wstring text)
{
	size_t start = 0;
	size_t end = text.len;

	while (start < end && iw_tool_is_space(text.p[start])) ++start;
	while (end > start && iw_tool_is_space(text.p[end - 1])) --end;
	return iw_wstring_sub(text, start, end - start);
}

/* The folder can be made, and is one: an existing folder is fine. */
static bool iw_tool_make_folder(iw_wstring folder)
{
	const int result = SHCreateDirectoryExW(NULL, folder.p, NULL);
	const DWORD attributes = GetFileAttributesW(folder.p);

	return (result == ERROR_SUCCESS || result == ERROR_ALREADY_EXISTS) && attributes != INVALID_FILE_ATTRIBUTES &&
	       (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

/* IW::Clamp: the lower bound when v is under it, the upper when v is over it. */
static int32_t iw_tool_clamp(int32_t v, int32_t lo, int32_t hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}

static void iw_tool_show(HWND dialog, int id, bool shown)
{
	HWND control = GetDlgItem(dialog, id);

	if (control != NULL) ShowWindow(control, shown ? SW_SHOW : SW_HIDE);
}

static void iw_tool_enable(HWND dialog, int id, bool enabled)
{
	HWND control = GetDlgItem(dialog, id);

	if (control != NULL) EnableWindow(control, enabled);
}

/* A control's rectangle in the dialog's client coordinates. */
static void iw_tool_client_rect(HWND dialog, int id, RECT* rc)
{
	GetWindowRect(GetDlgItem(dialog, id), rc);
	MapWindowPoints(NULL, dialog, (LPPOINT)rc, 2);
}

/* Moves a control by dy, its size kept (the legacy's OffsetChild). */
static void iw_tool_offset(HWND dialog, int id, int32_t dy)
{
	HWND control = GetDlgItem(dialog, id);
	RECT rc;

	if (control == NULL) return;
	iw_tool_client_rect(dialog, id, &rc);
	SetWindowPos(control, NULL, rc.left, rc.top + dy, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

/* The dialog's window, dy shorter. */
static void iw_tool_shorten(HWND dialog, int32_t dy)
{
	RECT rc;

	GetWindowRect(dialog, &rc);
	SetWindowPos(dialog, NULL, 0, 0, rc.right - rc.left, rc.bottom - rc.top - dy,
	             SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

/* A group box, dy shorter at its bottom edge. */
static void iw_tool_shorten_group(HWND dialog, int id, int32_t dy)
{
	RECT rc;

	iw_tool_client_rect(dialog, id, &rc);
	MoveWindow(GetDlgItem(dialog, id), rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top - dy, TRUE);
}

/* The readout (status lines, progress bars and report) shown or hidden, and the buttons and window with it. Shown, the
   buttons are back at their setup places and the window is its full height; hidden, both come up by the readout's height
   (the legacy's ShowProgress). */
static void iw_tool_show_progress(iw_tool_dlg* s, bool show)
{
	static const int progress[] = {IDC_STATUS, IDC_PROGRESS, IDC_STATUS2, IDC_PROGRESS2, IDC_REPORT};
	static const int buttons[] = {IDOK, IDCANCEL, IDHELP};
	const int32_t dy = show ? 0 : -s->progress_height;
	RECT rc;

	for (size_t i = 0; i < sizeof progress / sizeof progress[0]; ++i) iw_tool_show(s->dialog, progress[i], show);
	for (size_t i = 0; i < sizeof buttons / sizeof buttons[0]; ++i)
	{
		SetWindowPos(GetDlgItem(s->dialog, buttons[i]), NULL, s->buttons[i].left, s->buttons[i].top + dy, 0, 0,
		             SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
	}

	GetWindowRect(s->dialog, &rc);
	SetWindowPos(s->dialog, NULL, 0, 0, rc.right - rc.left, s->window_height + dy,
	             SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

/* The template is drawn at its full height with the readout at the bottom. This records what the readout takes and where
   the buttons are, then hides the readout for the setup mode (the legacy's MeasureAndCollapse). */
static void iw_tool_measure(iw_tool_dlg* s)
{
	static const int buttons[] = {IDOK, IDCANCEL, IDHELP};
	RECT status;
	RECT report;
	RECT window;

	GetWindowRect(GetDlgItem(s->dialog, IDC_STATUS), &status);
	GetWindowRect(GetDlgItem(s->dialog, IDC_REPORT), &report);
	GetWindowRect(s->dialog, &window);
	s->progress_height = report.bottom - status.top;
	s->window_height = window.bottom - window.top;
	for (size_t i = 0; i < sizeof buttons / sizeof buttons[0]; ++i)
		iw_tool_client_rect(s->dialog, buttons[i], &s->buttons[i]);
	iw_tool_show_progress(s, false);
}

/* The options page takes its own height, clamped to the host's (at least 16 pixels, as the legacy's IW::Clamp), at the
   host's place. Whatever the page gives back comes up: the Save to group, the readout and the buttons, and the options group
   and the window with them (the legacy's FitOptions). */
static void iw_tool_fit_options(iw_tool_dlg* s, RECT host)
{
	static const int below[] =
		{IDC_TOOL_DEST_GROUP, IDC_OVERWRITE, IDC_WRITE_FOLDER, IDC_FOLDER, IDC_BROWSE, IDC_STATUS, IDC_PROGRESS,
	     IDC_STATUS2,         IDC_PROGRESS2, IDC_REPORT,       IDOK,       IDCANCEL,   IDHELP};
	const int32_t host_height = host.bottom - host.top;
	RECT child;
	int32_t height;
	int32_t dy;

	if (s->page == NULL) return;
	GetWindowRect(s->page, &child);
	height = iw_tool_clamp(child.bottom - child.top, 16, host_height);
	dy = host_height - height;
	SetWindowPos(s->page, HWND_TOP, host.left, host.top, host.right - host.left, height, SWP_SHOWWINDOW);
	if (dy <= 0) return;

	for (size_t i = 0; i < sizeof below / sizeof below[0]; ++i) iw_tool_offset(s->dialog, below[i], -dy);
	iw_tool_shorten_group(s->dialog, IDC_TOOL_OPTIONS_GROUP, dy);
	iw_tool_shorten(s->dialog, dy);
}

/* The Save to group loses a row, the one of the Overwrite radio, which the legacy's ShrinkFromDestination brings up with
   the readout and the buttons. */
static void iw_tool_shrink_destination(iw_tool_dlg* s, int32_t dy)
{
	static const int below[] = {IDC_STATUS, IDC_PROGRESS, IDC_STATUS2, IDC_PROGRESS2,
	                            IDC_REPORT, IDOK,         IDCANCEL,    IDHELP};

	if (dy <= 0) return;
	for (size_t i = 0; i < sizeof below / sizeof below[0]; ++i) iw_tool_offset(s->dialog, below[i], -dy);
	iw_tool_shorten_group(s->dialog, IDC_TOOL_DEST_GROUP, dy);
	iw_tool_shorten(s->dialog, dy);
}

/* A tool that takes its files from its caller has no Files group: it goes, and everything under it comes up by the group's
   height (the legacy's CollapseSource). */
static void iw_tool_collapse_source(iw_tool_dlg* s)
{
	static const int source[] = {IDC_TOOL_FILES_GROUP, IDC_FILES_ALL, IDC_FILES_SELECTED, IDC_RECURSE};
	static const int below[] = {IDC_TOOL_OPTIONS_GROUP,
	                            IDC_TOOL_OPTIONS_HOST,
	                            IDC_TOOL_DEST_GROUP,
	                            IDC_OVERWRITE,
	                            IDC_WRITE_FOLDER,
	                            IDC_FOLDER,
	                            IDC_BROWSE,
	                            IDC_STATUS,
	                            IDC_PROGRESS,
	                            IDC_STATUS2,
	                            IDC_PROGRESS2,
	                            IDC_REPORT,
	                            IDOK,
	                            IDCANCEL,
	                            IDHELP};
	RECT group;
	RECT options;
	int32_t dy;

	iw_tool_client_rect(s->dialog, IDC_TOOL_FILES_GROUP, &group);
	iw_tool_client_rect(s->dialog, IDC_TOOL_OPTIONS_GROUP, &options);
	dy = options.top - group.top;
	for (size_t i = 0; i < sizeof source / sizeof source[0]; ++i) iw_tool_show(s->dialog, source[i], false);
	for (size_t i = 0; i < sizeof below / sizeof below[0]; ++i) iw_tool_offset(s->dialog, below[i], -dy);
	iw_tool_shorten(s->dialog, dy);
}

/* The Save to group has no Overwrite choice for these tools (the legacy's AllowOverwrite is false for each): its two radios
   go and the folder edit takes the row of the first, with Browse beside it, and the group, the readout and the buttons come up
   by that row. */
static void iw_tool_drop_overwrite(iw_tool_dlg* s)
{
	RECT radio;
	RECT overwrite;
	RECT edit;
	int32_t dy_row;

	iw_tool_show(s->dialog, IDC_OVERWRITE, false);
	iw_tool_show(s->dialog, IDC_WRITE_FOLDER, false);
	iw_tool_client_rect(s->dialog, IDC_WRITE_FOLDER, &radio);
	iw_tool_client_rect(s->dialog, IDC_OVERWRITE, &overwrite);
	iw_tool_client_rect(s->dialog, IDC_FOLDER, &edit);
	dy_row = radio.top - overwrite.top;
	SetWindowPos(GetDlgItem(s->dialog, IDC_FOLDER), NULL, radio.left, edit.top - dy_row, edit.right - radio.left,
	             edit.bottom - edit.top, SWP_NOZORDER | SWP_NOACTIVATE);
	iw_tool_offset(s->dialog, IDC_BROWSE, -dy_row);
	iw_tool_shrink_destination(s, dy_row);
}

/* The folder and Browse are usable while the run is not going. */
static void iw_tool_update_destination(iw_tool_dlg* s)
{
	iw_tool_enable(s->dialog, IDC_FOLDER, !s->running);
	iw_tool_enable(s->dialog, IDC_BROWSE, !s->running);
}

/* The report's two columns: the name a third of the control's width, the status the rest less the vertical scroll bar. */
static void iw_tool_insert_column(HWND list, int index, iw_wstring text, int32_t width)
{
	LVCOLUMNW column;

	memset(&column, 0, sizeof column);
	column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
	column.cx = width;
	column.pszText = (LPWSTR)text.p;
	column.iSubItem = index;
	SendMessageW(list, LVM_INSERTCOLUMNW, (WPARAM)index, (LPARAM)&column);
}

/* The folder Save to starts on when the tool keeps none: the current folder's subfolder of the tool's name, or the folder. */
static iw_wstring iw_tool_default_folder(iw_tool_dlg* s, iw_arena* a)
{
	if (s->ops->default_folder == NULL) return iw_arena_wstring(a, app.folder.path);
	return iw_path_join(a, app.folder.path, iw_wstring_cstr(s->ops->default_folder));
}

static int CALLBACK iw_tool_browse_proc(HWND window, UINT message, LPARAM lparam, LPARAM data)
{
	(void)lparam;
	if (message == BFFM_INITIALIZED && data != 0) SendMessageW(window, BFFM_SETSELECTION, FALSE, data);
	return 0;
}

/* The folder picker, opened on the folder the text names: a slash reads as a backslash, as the legacy's ParseStartingDirectory
   read it. Its result replaces the text. */
static void iw_tool_browse(iw_tool_dlg* s)
{
	const iw_arena_mark mark = iw_arena_save(&s->arena);
	const iw_wstring typed = iw_tool_trim(iw_dlg_item_text(&s->arena, s->dialog, IDC_FOLDER));
	wchar_t* start = (wchar_t*)iw_arena_array(&s->arena, typed.len + 1, sizeof(wchar_t), sizeof(wchar_t));
	PIDLIST_ABSOLUTE origin = NULL;
	BROWSEINFOW info;
	PIDLIST_ABSOLUTE pidl;
	wchar_t path[MAX_PATH];

	memcpy(start, typed.p, typed.len * sizeof(wchar_t));
	start[typed.len] = L'\0';
	for (size_t i = 0; i < typed.len; ++i)
	{
		if (start[i] == L'/') start[i] = L'\\';
	}
	if (typed.len > 0 && FAILED(SHParseDisplayName(start, NULL, &origin, 0, NULL))) origin = NULL;

	memset(&info, 0, sizeof info);
	info.hwndOwner = s->dialog;
	info.pszDisplayName = path;
	info.lpszTitle = L"Select Folder...";
	info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
	info.lpfn = iw_tool_browse_proc;
	info.lParam = (LPARAM)origin;
	pidl = SHBrowseForFolderW(&info);
	if (pidl != NULL)
	{
		if (SHGetPathFromIDListW(pidl, path)) SetDlgItemTextW(s->dialog, IDC_FOLDER, path);
		CoTaskMemFree(pidl);
	}
	if (origin != NULL) CoTaskMemFree(origin);
	iw_arena_restore(&s->arena, mark);
}

/* The Browse button's popup: the Select menu of IDR_POPUPS, Current Folder or Browse... Its commands come to the dialog. */
static void iw_tool_popup(iw_tool_dlg* s)
{
	const HWND button = GetDlgItem(s->dialog, IDC_BROWSE);
	HMENU holder;
	HMENU popup;
	RECT rc;
	TPMPARAMS tpm;

	if (button == NULL) return;
	GetWindowRect(button, &rc);
	holder = LoadMenuW(app.ui.instance, MAKEINTRESOURCEW(IDR_POPUPS));
	popup = holder != NULL ? GetSubMenu(holder, 2) : NULL;
	if (popup != NULL)
	{
		memset(&tpm, 0, sizeof tpm);
		tpm.cbSize = sizeof tpm;
		tpm.rcExclude = rc;
		TrackPopupMenuEx(popup, 0, rc.left, rc.bottom, s->dialog, &tpm);
	}
	if (holder != NULL) DestroyMenu(holder);
}

static void iw_tool_current_folder(iw_tool_dlg* s)
{
	const iw_arena_mark mark = iw_arena_save(&s->arena);

	iw_dlg_set_item_text(s->dialog, IDC_FOLDER, iw_arena_wstring(&s->arena, app.folder.path));
	iw_arena_restore(&s->arena, mark);
}

/* SetContext: a row for the file, with the OK glyph, scrolled into view, and the picture's bar back at zero. */
static void iw_tool_add_row(iw_tool_dlg* s, iw_wstring name)
{
	HWND list = GetDlgItem(s->dialog, IDC_REPORT);
	iw_wstring text = iw_arena_wstring(&s->run.scratch, name);
	LVITEMW item;

	memset(&item, 0, sizeof item);
	item.mask = LVIF_TEXT | LVIF_IMAGE;
	item.iItem = s->rows;
	item.iImage = IW_TOOL_IMAGE_OK;
	item.pszText = (LPWSTR)text.p;
	SendMessageW(list, LVM_INSERTITEMW, 0, (LPARAM)&item);
	SendMessageW(list, LVM_ENSUREVISIBLE, (WPARAM)s->rows, FALSE);
	s->run.row = s->rows;
	s->run.errored = false;
	s->rows++;
	SendDlgItemMessageW(s->dialog, IDC_PROGRESS, PBM_SETPOS, 0, 0);
}

/* SetError: the row in hand takes the error glyph and the text in its status column. Nothing is written before the first
   row. */
void iw_tool_error(iw_tool_run* run, iw_wstring text)
{
	HWND list = GetDlgItem(run->dialog, IDC_REPORT);
	iw_wstring copy = iw_arena_wstring(&run->scratch, text);
	LVITEMW item;

	if (run->row < 0) return;
	memset(&item, 0, sizeof item);
	item.mask = LVIF_IMAGE;
	item.iItem = run->row;
	item.iImage = IW_TOOL_IMAGE_ERROR;
	SendMessageW(list, LVM_SETITEMW, 0, (LPARAM)&item);

	memset(&item, 0, sizeof item);
	item.iSubItem = 1;
	item.pszText = (LPWSTR)copy.p;
	SendMessageW(list, LVM_SETITEMTEXTW, (WPARAM)run->row, (LPARAM)&item);
	run->errored = true;
}

void iw_tool_status(iw_tool_run* run, iw_wstring text)
{
	iw_dlg_set_item_text(run->dialog, IDC_STATUS2, iw_arena_wstring(&run->scratch, text));
}

bool iw_tool_output_folder(iw_tool_run* run, iw_arena* a, iw_wstring* folder)
{
	const iw_wstring path = run->relative.len == 0 ? iw_arena_wstring(a, run->base)
	                                               : iw_path_join(a, run->base, run->relative);

	if (!iw_tool_make_folder(path)) return false;
	*folder = path;
	return true;
}

bool iw_tool_is_source(iw_wstring source, iw_wstring path)
{
	return iw_wstring_eq_ci(source, path);
}

iw_wstring iw_tool_file_name(iw_arena* a, iw_wstring name, iw_wstring extension)
{
	const iw_wstring stem = iw_path_stem(name);
	const size_t cap = stem.len + extension.len + 2;
	wchar_t* buffer = (wchar_t*)iw_arena_array(a, cap, sizeof(wchar_t), sizeof(wchar_t));
	iw_wbuf b = iw_wbuf_make((iw_wslice){buffer, cap});

	iw_wbuf_add(&b, stem);
	iw_wbuf_add(&b, IW_WSTR("."));
	iw_wbuf_add(&b, extension);
	return iw_arena_wstring(a, iw_wbuf_text(&b));
}

iw_wstring iw_tool_skipped_text(iw_arena* a, iw_wstring name)
{
	const size_t cap = name.len + 64;
	wchar_t* buffer = (wchar_t*)iw_arena_array(a, cap, sizeof(wchar_t), sizeof(wchar_t));
	iw_wbuf b = iw_wbuf_make((iw_wslice){buffer, cap});

	iw_wbuf_add(&b, IW_WSTR("Skipped '"));
	iw_wbuf_add(&b, name);
	iw_wbuf_add(&b, IW_WSTR("': the destination is that file itself."));
	return iw_arena_wstring(a, iw_wbuf_text(&b));
}

iw_wstring iw_tool_path_text(iw_arena* a, uint32_t string_id, iw_wstring path)
{
	const iw_wstring args[1] = {path};
	return iw_dlg_format(a, iw_dlg_string(a, string_id), args, 1);
}

/* The name as the legacy makes it unique: the first free of file_name, then "stem (2).ext" to "stem (9999).ext". */
bool iw_tool_output_path(iw_arena* a, iw_wstring folder, iw_wstring file_name, iw_wstring* path)
{
	const iw_wstring first = iw_path_join(a, folder, file_name);
	const iw_wstring stem = iw_path_stem(file_name);
	const iw_wstring extension = iw_path_extension(file_name);
	const size_t cap = folder.len + file_name.len + 64;
	wchar_t* buffer;
	uint32_t n;

	if (!iw_path_exists(first))
	{
		*path = first;
		return true;
	}

	buffer = (wchar_t*)iw_arena_array(a, cap, sizeof(wchar_t), sizeof(wchar_t));
	for (n = 2; n < 10000; ++n)
	{
		iw_wbuf b = iw_wbuf_make((iw_wslice){buffer, cap});
		iw_wbuf_add(&b, folder);
		if (folder.len > 0 && folder.p[folder.len - 1] != L'\\') iw_wbuf_add(&b, IW_WSTR("\\"));
		iw_wbuf_add(&b, stem);
		iw_wbuf_add(&b, IW_WSTR(" ("));
		iw_wbuf_add_u64(&b, n);
		iw_wbuf_add(&b, IW_WSTR(")"));
		iw_wbuf_add(&b, extension);
		if (b.truncated) return false;

		{
			const iw_wstring candidate = iw_wbuf_text(&b);
			if (!iw_path_exists(candidate))
			{
				*path = iw_arena_wstring(a, candidate);
				return true;
			}
		}
	}
	return false;
}

static void iw_tool_picture(iw_tool_dlg* s, iw_wstring name, iw_wstring path)
{
	const iw_arena_mark mark = iw_arena_save(&s->run.scratch);

	iw_tool_add_row(s, name);
	iw_tool_status(&s->run, name);

	s->ops->item(&s->run, name, path);

	iw_arena_restore(&s->run.scratch, mark);
	iw_dlg_pump(s->dialog);
}

/* The high-level status names the folder being walked, as the legacy's IterateItems set it: "Processing Folder %s". */
static void iw_tool_folder_status(iw_tool_dlg* s, iw_wstring name)
{
	const iw_arena_mark mark = iw_arena_save(&s->arena);
	const iw_wstring args[1] = {iw_arena_wstring(&s->arena, name)};

	iw_dlg_set_item_text(s->dialog, IDC_STATUS,
	                     iw_dlg_format(&s->arena, iw_dlg_string(&s->arena, IDS_PROCESSING_FOLDER_FMT), args, 1));
	iw_arena_restore(&s->arena, mark);
}

/* A folder of the walk: its pictures and its subfolders, with the names of the folders above it for the output. */
static void iw_tool_walk(iw_tool_dlg* s, iw_wstring folder, iw_wstring name)
{
	iw_tool_run* run = &s->run;
	const iw_wstring saved = run->relative;
	const iw_arena_mark mark = iw_arena_save(&run->scratch);
	const iw_wstring pattern = iw_path_join(&run->scratch, folder, IW_WSTR("*"));
	WIN32_FIND_DATAW data;
	HANDLE find;

	run->relative = saved.len == 0 ? iw_arena_wstring(&s->arena, name) : iw_path_join(&s->arena, saved, name);
	iw_tool_folder_status(s, name);
	find = FindFirstFileW(pattern.p, &data);
	if (find == INVALID_HANDLE_VALUE)
	{
		iw_tool_add_row(s, name);
		iw_tool_error(run, IW_WSTR("Could not read this folder."));
	}
	else
	{
		do
		{
			const iw_arena_mark inner = iw_arena_save(&run->scratch);
			iw_wstring child_name;
			iw_wstring child;

			if (s->cancelled) break;
			if (wcscmp(data.cFileName, L".") == 0 || wcscmp(data.cFileName, L"..") == 0) continue;

			child_name = iw_arena_wstring(&run->scratch, iw_wstring_cstr(data.cFileName));
			child = iw_path_join(&run->scratch, folder, child_name);
			if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
			{
				if (s->ops->target->recurse) iw_tool_walk(s, child, child_name);
			}
			else
			{
				iw_tool_picture(s, child_name, child);
			}
			iw_arena_restore(&run->scratch, inner);
		} while (FindNextFileW(find, &data));
		FindClose(find);
	}

	run->relative = saved;
	iw_arena_restore(&run->scratch, mark);
}

/* The run (the legacy's OnStart and IterateItems). The title is the high-level status, then the tool's begin, then the
   folder's name. Each entry of the folder that the run takes is a row when it is a picture, and the overall bar moves to its
   share of the entries after it is done; a cancel is answered after the entry in hand, whose row then says Canceled. The
   tool's end follows, and the completion sets the bars to full and the status lines, and leaves Close as the focus. */
static void iw_tool_run_all(iw_tool_dlg* s)
{
	iw_tool_run* run = &s->run;
	const iw_tool_ops* ops = s->ops;
	const iw_arena_mark mark = iw_arena_save(&s->arena);
	const size_t count = iw_folder_count(&app.folder);
	uint64_t visited = 0;
	uint64_t done = 0;
	iw_wstring name;
	size_t i;

	iw_dlg_set_item_text(s->dialog, IDC_STATUS, iw_dlg_string(&s->arena, ops->title_id));

	if (ops->begin == NULL || ops->begin(run, ops->settings))
	{
		for (i = 0; i < count; ++i)
		{
			iw_item item;

			if (iw_folder_item(&app.folder, i, &item) && (!s->selected || (item.flags & IW_ITEM_SELECTED) != 0))
				++visited;
		}

		name = iw_path_file_name(app.folder.path);
		iw_tool_folder_status(s, name.len == 0 ? app.folder.path : name);

		for (i = 0; i < count && !s->cancelled; ++i)
		{
			iw_item item;

			if (!iw_folder_item(&app.folder, i, &item) || (s->selected && (item.flags & IW_ITEM_SELECTED) == 0))
				continue;
			{
				const iw_arena_mark inner = iw_arena_save(&run->scratch);
				iw_wstring item_name = iw_arena_wstring(&run->scratch, item.name);
				iw_wstring item_path = iw_arena_wstring(&run->scratch, item.path);

				if ((item.file_attributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
				{
					if (ops->target->recurse) iw_tool_walk(s, item_path, item_name);
				}
				else
				{
					iw_tool_picture(s, item_name, item_path);
				}
				iw_arena_restore(&run->scratch, inner);
			}

			SendDlgItemMessageW(s->dialog, IDC_PROGRESS2, PBM_SETPOS, (WPARAM)iw_tool_percent(done, visited), 0);
			iw_dlg_pump(s->dialog);
			if (s->cancelled)
			{
				iw_tool_error(run, iw_dlg_string(&s->arena, IDS_CANCELED));
				break;
			}
			++done;
		}
		if (ops->end != NULL) ops->end(run, ops->settings);
	}

	s->running = false;
	s->finished = true;
	SendDlgItemMessageW(s->dialog, IDC_PROGRESS, PBM_SETPOS, 100, 0);
	SendDlgItemMessageW(s->dialog, IDC_PROGRESS2, PBM_SETPOS, 100, 0);
	iw_dlg_set_item_text(s->dialog, IDC_STATUS2, iw_wstring_cstr(L""));
	iw_dlg_set_item_text(s->dialog, IDC_STATUS,
	                     s->cancelled ? iw_dlg_string(&s->arena, IDS_CANCELED)
	                                  : iw_dlg_string(&s->arena, ops->completed_id));
	iw_dlg_set_item_text(s->dialog, IDOK, iw_dlg_string(&s->arena, IDS_CLOSE));
	iw_tool_enable(s->dialog, IDOK, true);
	iw_tool_enable(s->dialog, IDCANCEL, false);
	SetFocus(GetDlgItem(s->dialog, IDOK));
	iw_arena_restore(&s->arena, mark);
}

/* EnterProgressMode: the setup controls and the page are disabled, Start is disabled, and the readout shows. */
static void iw_tool_enter_progress(iw_tool_dlg* s)
{
	static const int setup[] = {IDC_FILES_ALL,    IDC_FILES_SELECTED, IDC_RECURSE, IDC_OVERWRITE,
	                            IDC_WRITE_FOLDER, IDC_FOLDER,         IDC_BROWSE};

	s->running = true;
	for (size_t i = 0; i < sizeof setup / sizeof setup[0]; ++i) iw_tool_enable(s->dialog, setup[i], false);
	if (s->page != NULL) EnableWindow(s->page, FALSE);
	iw_tool_enable(s->dialog, IDOK, false);
	iw_tool_show_progress(s, true);
}

/* Start (the legacy's ApplySettings, then EnterProgressMode). The page's OnApplyOptions may veto the start. The folder text,
   trimmed, must name a folder that exists or can be made, and blank is an error. Then the settings are kept and the run is
   posted, so the dialog is in its run mode before anything long starts. Each check that fails leaves the dialog as it is. */
static void iw_tool_start(iw_tool_dlg* s)
{
	const iw_tool_ops* ops = s->ops;
	const iw_wstring folder = iw_arena_wstring(&s->arena,
	                                           iw_tool_trim(iw_dlg_item_text(&s->arena, s->dialog, IDC_FOLDER)));

	if (ops->apply_page != NULL && !ops->apply_page(s->page, ops->settings)) return;
	if (folder.len == 0 || !iw_tool_make_folder(folder))
	{
		const iw_wstring args[1] = {folder};
		const iw_wstring text = iw_dlg_format(&s->arena, iw_dlg_string(&s->arena, IDS_FAILEDTO_CREATE_FOLDER), args, 1);

		iw_ui_message(s->dialog, text, IW_WSTR("ImageWalker"), MB_ICONHAND | MB_OK | MB_HELP);
		return;
	}

	ops->target->folder_out = iw_arena_wstring(&app.settings.strings, folder);
	ops->target->recurse = IsDlgButtonChecked(s->dialog, IDC_RECURSE) == BST_CHECKED;
	ops->target->folder = true;
	ops->target->overwrite = false;
	s->selected = s->has_selection && IsDlgButtonChecked(s->dialog, IDC_FILES_SELECTED) == BST_CHECKED;

	s->run.base = folder;
	s->run.relative = iw_wstring_cstr(L"");
	iw_tool_enter_progress(s);
	PostMessageW(s->dialog, IW_TOOL_WM_RUN, 0, 0);
}

/* The setup, in the legacy's OnInitDialog order: centred on the owner, the title, the report's glyphs and columns, the Files
   group (its Selected radio on when the folder has a selection), the Files group gone for a tool that takes none, the options
   page in its hole, the Save to group without its Overwrite row, and the readout measured and hidden. */
static void iw_tool_init(iw_tool_dlg* s, HWND dialog)
{
	const iw_tool_ops* ops = s->ops;
	const HWND list = GetDlgItem(dialog, IDC_REPORT);
	const HWND host = GetDlgItem(dialog, IDC_TOOL_OPTIONS_HOST);
	RECT report;
	RECT rc;
	int32_t name_width;
	iw_wstring text;

	s->dialog = dialog;
	s->run.dialog = dialog;
	iw_dlg_center(dialog, GetWindow(dialog, GW_OWNER));
	SetWindowTextW(dialog, iw_dlg_string(&s->arena, ops->title_id).p);

	SendDlgItemMessageW(dialog, IDC_PROGRESS, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
	SendDlgItemMessageW(dialog, IDC_PROGRESS2, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

	GetClientRect(list, &report);
	SendMessageW(list, LVM_SETIMAGELIST, LVSIL_SMALL, (LPARAM)iw_toolbar_glyphs());
	name_width = (report.right - report.left) / 3;
	iw_tool_insert_column(list, 0, iw_dlg_string(&s->arena, IDS_FILE), name_width);
	iw_tool_insert_column(list, 1, iw_dlg_string(&s->arena, IDS_STATUS),
	                      report.right - report.left - name_width - GetSystemMetrics(SM_CXVSCROLL));

	s->has_selection = iw_folder_selected_count(&app.folder) > 0;
	s->selected_default = ops->selection != IW_TOOL_SELECTION_ALL && s->has_selection;
	CheckRadioButton(dialog, IDC_FILES_ALL, IDC_FILES_SELECTED,
	                 s->selected_default ? IDC_FILES_SELECTED : IDC_FILES_ALL);
	iw_tool_enable(dialog, IDC_FILES_SELECTED, s->has_selection);
	CheckDlgButton(dialog, IDC_RECURSE, ops->target->recurse ? BST_CHECKED : BST_UNCHECKED);
	if (!ops->allow_source) iw_tool_collapse_source(s);

	/* The page goes in the hole the template leaves for it: above the host in the Z-order, with WS_EX_CONTROLPARENT so Tab
	   reaches its controls. It is shown when the host is fitted. */
	if (ops->create_page != NULL) s->page = ops->create_page(dialog, ops->settings);
	if (s->page != NULL)
	{
		SetWindowLongPtrW(s->page, GWL_EXSTYLE,
		                  GetWindowLongPtrW(s->page, GWL_EXSTYLE) | (LONG_PTR)WS_EX_CONTROLPARENT);
		SetWindowPos(s->page, host, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
	}
	if (host != NULL)
	{
		iw_tool_client_rect(dialog, IDC_TOOL_OPTIONS_HOST, &rc);
		iw_tool_fit_options(s, rc);
		ShowWindow(host, SW_HIDE);
	}

	iw_tool_drop_overwrite(s);

	text = ops->target->folder_out.len > 0 ? ops->target->folder_out : iw_tool_default_folder(s, &s->arena);
	iw_dlg_set_item_text(dialog, IDC_FOLDER, iw_arena_wstring(&s->arena, text));
	iw_tool_update_destination(s);
	iw_tool_measure(s);
}

static void iw_tool_help(iw_tool_dlg* s)
{
	if (s->ops->help_id != 0) iw_help_open(s->dialog, s->ops->help_id);
}

static INT_PTR iw_tool_command(iw_tool_dlg* s, WORD id)
{
	switch (id)
	{
	case IDOK:
		if (s->finished) EndDialog(s->dialog, IDOK);
		else if (!s->running) iw_tool_start(s);
		return TRUE;
	case IDCANCEL:
		if (s->running)
		{
			s->cancelled = true;
			iw_tool_enable(s->dialog, IDCANCEL, false);
		}
		else if (!s->finished)
		{
			EndDialog(s->dialog, IDCANCEL);
		}
		return TRUE;
	case IDHELP: iw_tool_help(s); return TRUE;
	case IDC_BROWSE: iw_tool_popup(s); return TRUE;
	case ID_SELECT_BROWSE: iw_tool_browse(s); return TRUE;
	case ID_SELECT_CURRENTFOLDER: iw_tool_current_folder(s); return TRUE;
	}
	return FALSE;
}

static INT_PTR CALLBACK iw_tool_proc(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
	iw_tool_dlg* s = (iw_tool_dlg*)GetWindowLongPtrW(dialog, GWLP_USERDATA);

	switch (message)
	{
	case WM_INITDIALOG:
		s = (iw_tool_dlg*)lparam;
		SetWindowLongPtrW(dialog, GWLP_USERDATA, (LONG_PTR)s);
		iw_tool_init(s, dialog);
		return TRUE;
	case IW_TOOL_WM_RUN:
		if (s != NULL) iw_tool_run_all(s);
		return TRUE;
	case WM_COMMAND:
		if (s != NULL) return iw_tool_command(s, LOWORD(wparam));
		return FALSE;
	}
	return FALSE;
}

void iw_tool_dialog_run(HWND owner, const iw_tool_ops* ops)
{
	iw_tool_dlg state;

	memset(&state, 0, sizeof state);
	state.ops = ops;
	state.run.row = -1;
	iw_arena_init_growable(&state.arena, 4096);
	iw_arena_init_growable(&state.run.scratch, 4096);
	state.run.progress.ctx = &state;
	state.run.progress.cancelled = iw_tool_is_cancelled;
	state.run.progress.report = iw_tool_report_progress;

	DialogBoxParamW(app.ui.instance, MAKEINTRESOURCEW(IDD_TOOL), owner, iw_tool_proc, (LPARAM)&state);

	iw_arena_free(&state.run.scratch);
	iw_arena_free(&state.arena);
}
