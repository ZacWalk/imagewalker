/* ImageWalker 2.0, 2.2 and 2.3 in C: the Save changes prompt (ViewYesNoDlg.h), for the document and for the edit view.

   The prompt is IDD_YESNO, run modally. Its message is IDS_SAVE_CHANGES, which names the file and the changes, joined with
   ", ". Its picture is a preview drawn at the size of its control (IDC_PREVIEW), as the legacy CreatePreview at the control's
   client size. It has no default button, so focus starts on Yes, and Escape reaches Cancel (IDCANCEL), which refuses. */

#include "iw_dlg.h"

#include "iw_app.h"
#include "iw_file.h"
#include "iw_image.h"

#include "resource.h"

#include <windows.h>

typedef struct iw_yesno
{
	const iw_image* source; /* the picture the preview is made from */
	iw_wstring message;
	iw_image preview;
	bool has_preview;
} iw_yesno;

/* The preview at the control's client size, with its own arena. The scratch memory is freed before return. */
static void iw_yesno_make_preview(iw_yesno* yesno, HWND box)
{
	RECT rc;
	if (box == NULL || !GetClientRect(box, &rc) || yesno->source == NULL) return;

	iw_arena scratch;
	iw_arena_init_growable(&scratch, 0);
	iw_error error = {IW_OK, {0}};
	yesno->has_preview = iw_create_preview(yesno->source, rc.right - rc.left, rc.bottom - rc.top, false, &scratch,
	                                       &yesno->preview, &error) == IW_OK;
	iw_arena_free(&scratch);
}

/* The picture, centred in the control (CRender::DrawToDC at the bounding rectangle offset to the control's centre). */
static void iw_yesno_draw_preview(const iw_yesno* yesno, const DRAWITEMSTRUCT* item)
{
	const RECT box = item->rcItem;
	FillRect(item->hDC, &box, GetSysColorBrush(COLOR_BTNFACE));
	if (!yesno->has_preview || yesno->preview.page_count == 0) return;

	const int32_t width = yesno->preview.width;
	const int32_t height = yesno->preview.height;
	const int32_t dx = (box.left + (box.right - box.left) / 2) - width / 2;
	const int32_t dy = (box.top + (box.bottom - box.top) / 2) - height / 2;
	const RECT picture = {dx, dy, dx + width, dy + height};
	iw_draw_image(item->hDC, &yesno->preview, picture);
}

static INT_PTR CALLBACK iw_yesno_proc(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
	iw_yesno* yesno = (iw_yesno*)GetWindowLongPtrW(dialog, DWLP_USER);

	switch (message)
	{
	case WM_INITDIALOG:
		yesno = (iw_yesno*)lparam;
		SetWindowLongPtrW(dialog, DWLP_USER, (LONG_PTR)yesno);
		iw_dlg_center(dialog, GetWindow(dialog, GW_OWNER));
		iw_yesno_make_preview(yesno, GetDlgItem(dialog, IDC_PREVIEW));
		iw_dlg_set_item_text(dialog, IDC_MESSAGE, yesno->message);
		return TRUE;

	case WM_DRAWITEM:
		if (wparam == IDC_PREVIEW && yesno != NULL)
		{
			iw_yesno_draw_preview(yesno, (const DRAWITEMSTRUCT*)lparam);
			return TRUE;
		}
		return FALSE;

	case WM_COMMAND:
		switch (LOWORD(wparam))
		{
		case IDYES:
		case IDNO:
		case IDCANCEL: EndDialog(dialog, LOWORD(wparam)); return TRUE;
		}
		return FALSE;
	}
	return FALSE;
}

/* Runs the prompt with its message. Escape, or a failure to show it, refuses, so the picture is kept. */
static int iw_yesno_run(HWND owner, iw_yesno* yesno)
{
	iw_image_init(&yesno->preview);
	const INT_PTR result = DialogBoxParamW(app.ui.instance, MAKEINTRESOURCEW(IDD_YESNO), owner, iw_yesno_proc,
	                                       (LPARAM)yesno);
	iw_image_free(&yesno->preview);
	return result == IDYES || result == IDNO ? (int)result : IDCANCEL;
}

/* Joins parts with ", " into a, the way the legacy's AddToList builds a list. */
static iw_wstring iw_yesno_join(iw_arena* a, const iw_wstring* parts, size_t count)
{
	iw_wstring out = {NULL, 0};
	size_t total = 0;
	for (size_t i = 0; i < count; ++i) total += parts[i].len + (i > 0 ? 2 : 0);
	wchar_t* p = (wchar_t*)iw_arena_alloc_uninit(a, (total + 1) * sizeof(wchar_t), sizeof(wchar_t));
	if (p == NULL) return out;
	size_t at = 0;
	for (size_t i = 0; i < count; ++i)
	{
		if (i > 0)
		{
			p[at++] = L',';
			p[at++] = L' ';
		}
		if (parts[i].len > 0) memcpy(p + at, parts[i].p, parts[i].len * sizeof(wchar_t));
		at += parts[i].len;
	}
	p[at] = L'\0';
	out.p = p;
	out.len = at;
	return out;
}

/* The changes of a document: its undo actions, oldest first (ViewModelState's GetChangesList). */
static iw_wstring iw_yesno_doc_changes(iw_arena* a, const iw_doc_state* doc)
{
	iw_wstring parts[IW_UNDO_LIMIT];
	size_t count = 0;
	for (uint32_t i = 0; i < doc->undo_count && count < IW_UNDO_LIMIT; ++i)
	{
		const iw_undo_block* undo = doc->undo[i];
		if (undo == NULL) continue;
		parts[count++] = iw_utf8_to_wide(a, iw_block_string(&undo->block, undo->action));
	}
	return iw_yesno_join(a, parts, count);
}

/* The changes of an edit: Geometry, then Colour (ViewEdit's HasGeometry and HasColor). */
static iw_wstring iw_yesno_edit_changes(iw_arena* a, bool geometry, bool colour)
{
	iw_wstring parts[2];
	size_t count = 0;
	if (geometry) parts[count++] = iw_dlg_string(a, IDS_EDIT_GEOMETRY);
	if (colour) parts[count++] = iw_dlg_string(a, IDS_EDIT_COLOR);
	return iw_yesno_join(a, parts, count);
}

int iw_dlg_save_changes_doc(HWND owner, const iw_doc_state* doc)
{
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	const iw_wstring args[2] = {iw_path_file_name(doc->path), iw_yesno_doc_changes(&a, doc)};
	iw_yesno yesno;
	memset(&yesno, 0, sizeof yesno);
	yesno.source = &doc->image;
	yesno.message = iw_dlg_format(&a, iw_dlg_string(&a, IDS_SAVE_CHANGES), args, 2);
	const int result = iw_yesno_run(owner, &yesno);
	iw_arena_free(&a);
	return result;
}

int iw_dlg_save_changes_edit(HWND owner, const iw_image* preview, iw_wstring file_name, bool geometry, bool colour)
{
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	const iw_wstring args[2] = {file_name, iw_yesno_edit_changes(&a, geometry, colour)};
	iw_yesno yesno;
	memset(&yesno, 0, sizeof yesno);
	yesno.source = preview;
	yesno.message = iw_dlg_format(&a, iw_dlg_string(&a, IDS_SAVE_CHANGES), args, 2);
	const int result = iw_yesno_run(owner, &yesno);
	iw_arena_free(&a);
	return result;
}
