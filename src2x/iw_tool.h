/* ImageWalker 2.0, 2.2 and 2.3 in C: the batch tools and their two-mode dialog (WP10).

   Each tool is a dialog with two pages, as the legacy CToolDlg was: the options page (its own template, IDD_TOOL_OPT_*) and
   the run page, where the tool reads the folder's pictures (the selection, or the folder), writes its output beside each
   source or into FolderOut, and shows a report with the columns "File" and "Status". The run is on the UI thread, and the
   messages are pumped from the progress callbacks, so Cancel and Close are answered while it runs. The tools' settings are
   read and written at the start and end of each run (iw_settings.h: ConvertTool, ResizeTool, JpegTool and
   ContactSheetTool). */

#ifndef IW_TOOL_H
#define IW_TOOL_H

#include "iw_base.h"
#include "iw_settings.h"
#include "iw_sys.h"
#include "iw_text.h"
#include "iw_work.h"

#include <stdbool.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- The batch tool dialog (iw_tool_dialog.c) ----------------------------------------------------------------------- */

struct iw_tool_run;

/* Which pictures a run takes: the dialog's own choice (the selection when there is one, else all), or fixed by the tool. */
typedef enum iw_tool_selection
{
	IW_TOOL_SELECTION_AUTO,     /* the selection when one exists, else every item of the folder */
	IW_TOOL_SELECTION_SELECTED, /* the same start, for a tool whose Files group is hidden: the selection when one exists */
	IW_TOOL_SELECTION_ALL       /* every item of the folder */
} iw_tool_selection;

/* A tool as the dialog runs it: its captions, its options page, its settings and its work on each picture. The dialog walks
   the folder (and the folders under it, when Include subfolders is set) and calls item once for each file, after the picture's
   row is in the report; begin and end bracket the run. Everything runs on the UI thread. */
typedef struct iw_tool_ops
{
	uint32_t title_id;           /* the dialog's caption */
	uint32_t completed_id;       /* the status line once the run completes (not cancelled) */
	uint32_t help_id;            /* the help context Help opens */
	bool allow_source;           /* false: the Files group is not shown (the contact sheet) */
	iw_tool_selection selection; /* which pictures the run takes */
	const wchar_t*
		default_folder; /* the subfolder of the current folder that Save to starts on when none is kept; null for the folder */
	iw_tool_target* target; /* Include subfolders and Save to: the dialog reads and writes them */
	void* settings;         /* the tool's own settings: its page reads and writes them, its run uses them */
	HWND (*create_page)(HWND parent, void* settings);       /* the options page, a child of parent; null for none */
	bool (*apply_page)(HWND page, void* settings);          /* at Start: false keeps the dialog open */
	bool (*begin)(struct iw_tool_run* run, void* settings); /* once, before the first picture: false ends the run */
	void (*end)(struct iw_tool_run* run, void* settings);   /* once, after the last picture, or after a cancel */
	void (*item)(struct iw_tool_run* run, iw_wstring name, iw_wstring path); /* one file: its name, and its full path */
} iw_tool_ops;

/* One run, as the tool's begin, item and end see it. The output folder is base, followed by the names of the subfolders the
   picture is in (Include subfolders). */
typedef struct iw_tool_run
{
	HWND dialog;
	iw_progress progress; /* polled by the codec between its steps: the cancel, and the picture's progress bar */
	iw_arena scratch;     /* the strings of the picture in hand, restored after it */
	iw_wstring base;      /* the output folder, without a trailing backslash */
	iw_wstring relative;  /* the subfolder names under base, "sub\deeper": empty at the top */
	int32_t row;          /* the report row of the picture in hand; -1 before the first row */
	bool errored;         /* the picture in hand has an error */
} iw_tool_run;

/* Runs a tool's dialog modally over owner. Returns when the dialog closes. */
void iw_tool_dialog_run(HWND owner, const iw_tool_ops* ops);

/* The services of a run. */
/* The output folder of the picture in hand: base, then relative. It is created when it does not exist, and written to folder
   in a. False when it cannot be created. */
bool iw_tool_output_folder(iw_tool_run* run, iw_arena* a, iw_wstring* folder);
/* The path of a file named file_name in folder, made unique as the legacy does: when it exists, "name (2).ext" to
   "name (9999).ext" are tried in turn. The path is written to a. False when every candidate exists. */
bool iw_tool_output_path(iw_arena* a, iw_wstring folder, iw_wstring file_name, iw_wstring* path);
/* Whether path is the picture's own source: a write there would replace it, so the picture is reported as skipped. */
bool iw_tool_is_source(iw_wstring source, iw_wstring path);
/* The picture in hand has an error: its row takes the error icon and the text. */
void iw_tool_error(iw_tool_run* run, iw_wstring text);
/* The status line under the picture's progress bar. */
void iw_tool_status(iw_tool_run* run, iw_wstring text);
/* The file name of name with its extension replaced by extension (without its dot), in a: "photo.jpg" becomes "photo.JPG". */
iw_wstring iw_tool_file_name(iw_arena* a, iw_wstring name, iw_wstring extension);
/* The status of a picture the output would replace, in a: "Skipped 'name': the destination is that file itself." */
iw_wstring iw_tool_skipped_text(iw_arena* a, iw_wstring name);
/* The string table's text with its one %s filled with path, in a: "The destination file '%s' cannot be opened or created." */
iw_wstring iw_tool_path_text(iw_arena* a, uint32_t string_id, iw_wstring path);

/* ---- The tools ------------------------------------------------------------------------------------------------------ */

/* The help contexts of the tools (include\iw\helpids.h). */
#define IW_HELP_PROCESSCATALOGUE 131084
#define IW_HELP_TOOL_CONVERT 131251
#define IW_HELP_TOOL_JPEG 131254
#define IW_HELP_TOOL_RESIZE 131257

/* Convert Images (ID_TOOLS_CONVERTIMAGES): saves each picture as the chosen format, with its quality. */
void iw_tool_convert_run(HWND owner);
/* Lossless JPEG (ID_TOOLS_LOSSLESS): turns, mirrors, greyscale and the edge trim, with no re-compression of the pixels. */
void iw_tool_jpeg_run(HWND owner);
/* Resize Images (ID_TOOLS_RESIZE): scales each picture to the size and filter the tool holds. */
void iw_tool_resize_run(HWND owner);
/* Save Contact Sheet (ID_FILE_PRINTING_SAVECONTACTSHEET): writes the contact sheet pages of the folder's pictures, laid out with
   print (the print view's settings). */
void iw_tool_contact_sheet_run(HWND owner, const iw_print_settings* print);

#ifdef __cplusplus
}
#endif

#endif
