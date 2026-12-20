/* ImageWalker 2.0, 2.2 and 2.3 in C: the progress dialog (ViewProgressDlg.h), which long work reports through.

   The dialog is modeless, as the legacy CProgressDlg was: it is created owned by its owner, which is disabled while the
   dialog is open, and the operation runs on the UI thread. Each report sets the first bar to the percentage of done over the
   total, clamped, by MulDiv, and writes the percentage ("%d%%") when it changes. The report pumps the messages of the UI
   thread, so the dialog repaints and answers Cancel while the work goes on. Cancel sets a flag and keeps the dialog open;
   the operation polls the flag between its steps (iw_progress). IDD_PROGRESS_ADVANCED has a second bar and status line. */

#include "iw_dlg.h"

#include "iw_app.h"
#include "iw_image.h"

#include "resource.h"

#include <commctrl.h>
#include <windows.h>

/* The percentage of current over total: clamped to total, over at least one, rounded as MulDiv rounds. */
static int32_t iw_dlg_percent(uint32_t current, uint32_t total)
{
	const int32_t cap = INT32_MAX;
	const int32_t done = (int32_t)(current < (uint32_t)cap ? current : (uint32_t)cap);
	const int32_t all = (int32_t)(total < (uint32_t)cap ? total : (uint32_t)cap);
	const int32_t clamped = done < all ? done : all;
	const int32_t denominator = all > 1 ? all : 1;
	return iw_mul_div(clamped, 100, denominator);
}

static void iw_dlg_progress_enable_owner(iw_dlg_progress* progress)
{
	if (progress->owner_disabled && progress->owner != NULL) EnableWindow(progress->owner, TRUE);
	progress->owner_disabled = false;
}

static void iw_dlg_progress_set_percent(iw_dlg_progress* progress, HWND bar, HWND text, int32_t* last, int32_t value)
{
	if (*last == value) return;
	*last = value;
	SendMessageW(bar, PBM_SETPOS, (WPARAM)value, 0);
	if (text != NULL)
	{
		wchar_t label[16];
		swprintf_s(label, sizeof label / sizeof label[0], L"%d%%", (int)value);
		SetWindowTextW(text, label);
	}
	iw_dlg_pump(progress->window);
}

static INT_PTR CALLBACK iw_dlg_progress_proc(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
	iw_dlg_progress* progress = (iw_dlg_progress*)GetWindowLongPtrW(dialog, DWLP_USER);

	switch (message)
	{
	case WM_INITDIALOG:
	{
		progress = (iw_dlg_progress*)lparam;
		SetWindowLongPtrW(dialog, DWLP_USER, (LONG_PTR)progress);
		SendDlgItemMessageW(dialog, IDC_PROGRESS, PBM_SETRANGE32, 0, 100);
		if (GetDlgItem(dialog, IDC_PROGRESS2) != NULL)
		{
			SendDlgItemMessageW(dialog, IDC_PROGRESS2, PBM_SETRANGE32, 0, 100);
		}
		return FALSE;
	}

	case WM_COMMAND:
		if (LOWORD(wparam) == IDCANCEL && progress != NULL)
		{
			/* Cancel asks the work to stop and keeps the dialog up, as the legacy did. */
			progress->cancelled = true;
			return TRUE;
		}
		return FALSE;
	}
	return FALSE;
}

static bool iw_dlg_progress_cancelled_cb(void* ctx)
{
	return ((const iw_dlg_progress*)ctx)->cancelled;
}

static void iw_dlg_progress_report_cb(void* ctx, uint32_t done, uint32_t total)
{
	iw_dlg_progress* progress = (iw_dlg_progress*)ctx;
	if (progress->window == NULL) return;
	iw_dlg_progress_set_percent(progress, GetDlgItem(progress->window, IDC_PROGRESS),
	                            GetDlgItem(progress->window, IDC_PERCENT), &progress->percent,
	                            iw_dlg_percent(done, total));
}

bool iw_dlg_progress_open(iw_dlg_progress* progress, HWND owner, uint32_t title_id, bool advanced)
{
	memset(progress, 0, sizeof *progress);
	progress->owner = owner;
	progress->percent = -1;
	progress->percent_high = -1;
	progress->callbacks.ctx = progress;
	progress->callbacks.cancelled = iw_dlg_progress_cancelled_cb;
	progress->callbacks.report = iw_dlg_progress_report_cb;

	const UINT template_id = advanced ? IDD_PROGRESS_ADVANCED : IDD_PROGRESS;
	progress->window = CreateDialogParamW(app.ui.instance, MAKEINTRESOURCEW(template_id), owner, iw_dlg_progress_proc,
	                                      (LPARAM)progress);
	if (progress->window == NULL) return false;

	wchar_t title[128];
	if (LoadStringW(app.ui.instance, title_id, title, (int)(sizeof title / sizeof title[0])) > 0)
	{
		SetWindowTextW(progress->window, title);
	}

	iw_dlg_center(progress->window, owner);
	ShowWindow(progress->window, SW_SHOW);

	/* The owner is disabled while the dialog is up, and enabled again when it closes, only if it was enabled before. */
	if (owner != NULL && IsWindowEnabled(owner))
	{
		EnableWindow(owner, FALSE);
		progress->owner_disabled = true;
	}
	return true;
}

void iw_dlg_progress_close(iw_dlg_progress* progress)
{
	iw_dlg_progress_enable_owner(progress);
	if (progress->window != NULL)
	{
		DestroyWindow(progress->window);
		progress->window = NULL;
	}
}

iw_progress iw_dlg_progress_callbacks(iw_dlg_progress* progress)
{
	return progress->callbacks;
}

void iw_dlg_progress_status(iw_dlg_progress* progress, iw_wstring text)
{
	if (progress->window == NULL) return;
	iw_dlg_set_item_text(progress->window, IDC_STATUS, text);
	iw_dlg_pump(progress->window);
}

void iw_dlg_progress_status_high(iw_dlg_progress* progress, iw_wstring text)
{
	if (progress->window == NULL) return;
	iw_dlg_set_item_text(progress->window, IDC_STATUS2, text);
	iw_dlg_pump(progress->window);
}

void iw_dlg_progress_pump(iw_dlg_progress* progress)
{
	iw_dlg_pump(progress->window);
}
