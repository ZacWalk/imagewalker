/* ImageWalker 2.0, 2.2 and 2.3 in C: Lossless JPEG (ID_TOOLS_LOSSLESS), the batch tool that turns, mirrors and greyscales JPEG
   files by their coefficients, with no pixel decoded or recompressed (WP10).

   The page is IDD_TOOL_OPT_JPEG: one transformation (none, the two mirrors or the three turns) and the four options. The
   transformation the run applies is the first one the settings hold, in the legacy's order: mirror left to right, mirror top
   to bottom, a quarter turn right, half a turn, a quarter turn left. Each file is read whole, transformed into a temporary
   beside its output and committed under its own name; a file that is not a JPEG is reported as a failed load. */

#include "iw_app.h"
#include "iw_codec.h"
#include "iw_dlg.h"
#include "iw_file.h"
#include "iw_tool.h"

#include "resource.h"

#include <string.h>

static iw_jpeg_turn iw_jpeg_turn_of(const iw_jpeg_tool* t)
{
	if (t->mirror_lr) return IW_JPEG_TURN_MIRROR_LR;
	if (t->mirror_tb) return IW_JPEG_TURN_MIRROR_TB;
	if (t->rotate_90) return IW_JPEG_TURN_RIGHT;
	if (t->rotate_180) return IW_JPEG_TURN_180;
	if (t->rotate_270) return IW_JPEG_TURN_LEFT;
	return IW_JPEG_TURN_NONE;
}

static int iw_jpeg_radio_of(const iw_jpeg_tool* t)
{
	if (t->mirror_lr) return IDC_MIRROR_LR;
	if (t->mirror_tb) return IDC_MIRROR_TB;
	if (t->rotate_90) return IDC_ROTATE_90;
	if (t->rotate_180) return IDC_ROTATE_180;
	if (t->rotate_270) return IDC_ROTATE_270;
	return IDC_NONE;
}

static INT_PTR CALLBACK iw_jpeg_page_proc(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
	iw_jpeg_tool* t = (iw_jpeg_tool*)GetWindowLongPtrW(dialog, GWLP_USERDATA);

	(void)wparam;
	switch (message)
	{
	case WM_INITDIALOG:
		t = (iw_jpeg_tool*)lparam;
		SetWindowLongPtrW(dialog, GWLP_USERDATA, (LONG_PTR)t);
		CheckRadioButton(dialog, IDC_NONE, IDC_ROTATE_270, iw_jpeg_radio_of(t));
		CheckDlgButton(dialog, IDC_DROP_EDGE, t->drop_edge ? BST_CHECKED : BST_UNCHECKED);
		CheckDlgButton(dialog, IDC_OPTIMIZE, t->optimize ? BST_CHECKED : BST_UNCHECKED);
		CheckDlgButton(dialog, IDC_PROGRESSIVE, t->progressive ? BST_CHECKED : BST_UNCHECKED);
		CheckDlgButton(dialog, IDC_GREYSCALE, t->grey_scale ? BST_CHECKED : BST_UNCHECKED);
		return TRUE;
	}
	return FALSE;
}

static HWND iw_jpeg_create_page(HWND parent, void* settings)
{
	return CreateDialogParamW(app.ui.instance, MAKEINTRESOURCEW(IDD_TOOL_OPT_JPEG), parent, iw_jpeg_page_proc,
	                          (LPARAM)settings);
}

static bool iw_jpeg_apply(HWND page, void* settings)
{
	iw_jpeg_tool* t = (iw_jpeg_tool*)settings;

	t->mirror_lr = IsDlgButtonChecked(page, IDC_MIRROR_LR) == BST_CHECKED;
	t->mirror_tb = IsDlgButtonChecked(page, IDC_MIRROR_TB) == BST_CHECKED;
	t->rotate_90 = IsDlgButtonChecked(page, IDC_ROTATE_90) == BST_CHECKED;
	t->rotate_180 = IsDlgButtonChecked(page, IDC_ROTATE_180) == BST_CHECKED;
	t->rotate_270 = IsDlgButtonChecked(page, IDC_ROTATE_270) == BST_CHECKED;
	t->drop_edge = IsDlgButtonChecked(page, IDC_DROP_EDGE) == BST_CHECKED;
	t->optimize = IsDlgButtonChecked(page, IDC_OPTIMIZE) == BST_CHECKED;
	t->progressive = IsDlgButtonChecked(page, IDC_PROGRESSIVE) == BST_CHECKED;
	t->grey_scale = IsDlgButtonChecked(page, IDC_GREYSCALE) == BST_CHECKED;
	return true;
}

/* The file's bytes, whole, in the run's scratch memory (restored after the picture). */
static bool iw_jpeg_read(iw_tool_run* run, iw_wstring path, iw_view_u8* bytes)
{
	HANDLE file = CreateFileW(path.p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	LARGE_INTEGER size;
	iw_slice_u8 buffer;
	DWORD read = 0;
	bool ok = false;

	if (file == INVALID_HANDLE_VALUE) return false;
	if (GetFileSizeEx(file, &size) && size.QuadPart >= 0 && size.QuadPart <= (LONGLONG)0xFFFFFFFFu)
	{
		buffer = iw_arena_bytes(&run->scratch, (size_t)size.QuadPart);
		ok = ReadFile(file, buffer.p, (DWORD)buffer.len, &read, NULL) && read == (DWORD)buffer.len;
		if (ok) *bytes = iw_slice_u8_view(buffer);
	}
	CloseHandle(file);
	return ok;
}

static void iw_jpeg_item(iw_tool_run* run, iw_wstring name, iw_wstring path)
{
	const iw_jpeg_tool* t = &app.settings.jpeg_tool;
	iw_wstring folder;
	iw_wstring candidate;
	iw_wstring target;
	iw_view_u8 bytes;
	iw_jpeg_options options;
	iw_file_temp temp;
	iw_status status;
	iw_error error;

	if (!iw_tool_output_folder(run, &run->scratch, &folder))
	{
		iw_tool_error(run, iw_tool_path_text(&run->scratch, IDS_FAILEDTO_CREATE_FOLDER, run->base));
		return;
	}
	candidate = iw_path_join(&run->scratch, folder, name);
	if (iw_tool_is_source(path, candidate))
	{
		iw_tool_error(run, iw_tool_skipped_text(&run->scratch, name));
		return;
	}
	if (!iw_tool_output_path(&run->scratch, folder, name, &target))
	{
		iw_tool_error(run, iw_tool_path_text(&run->scratch, IDS_FAILEDTO_CREATE_FILE, candidate));
		return;
	}
	if (!iw_jpeg_read(run, path, &bytes))
	{
		iw_tool_error(run, iw_dlg_string(&run->scratch, IDS_FAILEDTOLOAD));
		return;
	}

	iw_tool_status(run, iw_dlg_string(&run->scratch, IDS_JPEGTRANSFORM));
	memset(&options, 0, sizeof options);
	options.turn = iw_jpeg_turn_of(t);
	options.trim_edges = t->drop_edge;
	options.grey_scale = t->grey_scale;
	options.optimize = t->optimize;
	options.progressive = t->progressive;

	if (iw_file_temp_create(&temp, target, IW_WSTR(".iw-output-"), false) != IW_OK)
	{
		iw_tool_error(run, iw_tool_path_text(&run->scratch, IDS_FAILEDTO_CREATE_FILE, target));
		return;
	}
	status = iw_jpeg_transform(bytes, &options, run->progress, &temp, &error);
	if (status == IW_OK)
	{
		if (iw_file_temp_commit(&temp, run->progress) != IW_OK)
			iw_tool_error(run, iw_tool_path_text(&run->scratch, IDS_FAILEDTO_CREATE_FILE, target));
		return;
	}

	iw_file_temp_abort(&temp);
	if (status == IW_MALFORMED || status == IW_TRUNCATED || status == IW_UNSUPPORTED)
		iw_tool_error(run, iw_dlg_string(&run->scratch, IDS_FAILEDTOLOAD));
	else if (status != IW_CANCELLED)
		iw_tool_error(run, iw_tool_path_text(&run->scratch, IDS_FAILEDTO_CREATE_FILE, target));
}

void iw_tool_jpeg_run(HWND owner)
{
	const iw_tool_ops ops = {
		.title_id = IDS_TOOL_JPEG_TITLE,
		.completed_id = IDS_TOOL_JPEG_COMPLETED,
		.help_id = IW_HELP_TOOL_JPEG,
		.allow_source = true,
		.selection = IW_TOOL_SELECTION_AUTO,
		.default_folder = L"Transformed",
		.target = &app.settings.jpeg_tool.target,
		.settings = &app.settings.jpeg_tool,
		.create_page = iw_jpeg_create_page,
		.apply_page = iw_jpeg_apply,
		.begin = NULL,
		.end = NULL,
		.item = iw_jpeg_item,
	};

	iw_tool_dialog_run(owner, &ops);
}
