/* ImageWalker 2.0, 2.2 and 2.3 in C: Convert Images (ID_TOOLS_CONVERTIMAGES), the batch tool that saves each picture as the
   format the options page chooses, with that format's settings (WP10).

   The page is IDD_TOOL_OPT_CONVERT: the list of the formats that can be saved, with the JPEG settings panel under JPEG. Each
   picture is decoded whole, encoded by the chosen loader into a temporary beside its output, and committed under the
   picture's name with the format's extension. A picture that exists already gets "name (2)", as the legacy's unique names do;
   a picture whose output would be its own source is reported as skipped. */

#include "iw_app.h"
#include "iw_codec.h"
#include "iw_dlg.h"
#include "iw_file.h"
#include "iw_tool.h"

#include "resource.h"

#include <string.h>

/* The page's list and its copy of the codec settings, which Start applies to the tool. */
static iw_dlg_loaders s_loaders;
static iw_codec_settings s_page_codec;
static iw_convert_tool* s_tool;
static const iw_loader* s_loader;

static INT_PTR CALLBACK iw_convert_page_proc(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message)
	{
	case WM_INITDIALOG:
		s_tool = (iw_convert_tool*)lparam;
		s_page_codec = s_tool->codec;
		iw_dlg_loaders_init(&s_loaders, dialog, IDC_COMBOBOXEX, IDC_SETTINGS_HOST, IDC_NO_OPTIONS, &s_page_codec,
		                    s_tool->loader);
		return TRUE;
	case WM_COMMAND:
		if (LOWORD(wparam) == IDC_COMBOBOXEX && HIWORD(wparam) == CBN_SELCHANGE) iw_dlg_loaders_changed(&s_loaders);
		return FALSE;
	}
	return FALSE;
}

static HWND iw_convert_create_page(HWND parent, void* settings)
{
	return CreateDialogParamW(app.ui.instance, MAKEINTRESOURCEW(IDD_TOOL_OPT_CONVERT), parent, iw_convert_page_proc,
	                          (LPARAM)settings);
}

static bool iw_convert_apply(HWND page, void* settings)
{
	iw_convert_tool* tool = (iw_convert_tool*)settings;
	const iw_loader* loader = iw_dlg_loaders_selected(&s_loaders);

	(void)page;
	if (loader != NULL) tool->loader = loader->key;
	tool->codec = s_page_codec;
	return true;
}

static bool iw_convert_begin(iw_tool_run* run, void* settings)
{
	iw_convert_tool* tool = (iw_convert_tool*)settings;

	(void)run;
	s_tool = tool;
	s_loader = iw_loader_find(tool->loader);
	return s_loader != NULL;
}

static void iw_convert_item(iw_tool_run* run, iw_wstring name, iw_wstring path)
{
	iw_image image;
	iw_error error;
	iw_status status;
	iw_wstring folder;
	iw_wstring file_name;
	iw_wstring target;
	iw_file_temp temp;

	iw_image_init(&image);
	status = iw_load_file(path, &run->scratch, run->progress, &image, &error);
	if (status == IW_CANCELLED)
	{
		iw_image_free(&image);
		return;
	}
	if (status != IW_OK || image.page_count == 0)
	{
		iw_tool_error(run, iw_dlg_string(&run->scratch, IDS_FAILEDTOLOAD));
		iw_image_free(&image);
		return;
	}

	if (!iw_tool_output_folder(run, &run->scratch, &folder))
	{
		iw_tool_error(run, iw_tool_path_text(&run->scratch, IDS_FAILEDTO_CREATE_FOLDER, run->base));
		iw_image_free(&image);
		return;
	}

	file_name = iw_tool_file_name(&run->scratch, name, s_loader->extension_default);
	target = iw_path_join(&run->scratch, folder, file_name);
	if (iw_tool_is_source(path, target))
	{
		iw_tool_error(run, iw_tool_skipped_text(&run->scratch, name));
		iw_image_free(&image);
		return;
	}
	if (!iw_tool_output_path(&run->scratch, folder, file_name, &target))
	{
		iw_tool_error(run, iw_dlg_string(&run->scratch, IDS_FAILEDTOWRITEFILE));
		iw_image_free(&image);
		return;
	}

	if (iw_file_temp_create(&temp, target, IW_WSTR(".iw-output-"), false) != IW_OK)
	{
		iw_tool_error(run, iw_dlg_string(&run->scratch, IDS_FAILEDTOWRITEFILE));
		iw_image_free(&image);
		return;
	}
	status = iw_save_image(&image, s_loader, &s_tool->codec, &temp, run->progress, &error);
	if (status != IW_OK)
	{
		iw_file_temp_abort(&temp);
		if (status != IW_CANCELLED) iw_tool_error(run, iw_dlg_string(&run->scratch, IDS_FAILEDTOWRITEFILE));
	}
	else if (iw_file_temp_commit(&temp, run->progress) != IW_OK)
	{
		iw_tool_error(run, iw_dlg_string(&run->scratch, IDS_FAILEDTOWRITEFILE));
	}
	iw_image_free(&image);
}

void iw_tool_convert_run(HWND owner)
{
	const iw_tool_ops ops = {
		.title_id = IDS_TOOL_CONV_TITLE,
		.completed_id = IDS_TOOL_CONV_COMPLETED,
		.help_id = IW_HELP_TOOL_CONVERT,
		.allow_source = true,
		.selection = IW_TOOL_SELECTION_AUTO,
		.default_folder = L"Converted",
		.target = &app.settings.convert_tool.target,
		.settings = &app.settings.convert_tool,
		.create_page = iw_convert_create_page,
		.apply_page = iw_convert_apply,
		.begin = iw_convert_begin,
		.end = NULL,
		.item = iw_convert_item,
	};

	iw_tool_dialog_run(owner, &ops);
}
