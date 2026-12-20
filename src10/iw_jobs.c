#include "iw_app.h"

/* The path as UTF-8, copied into the job's own arena: the loaders take UTF-8. */
static iw_string job_path_utf8(iw_job* job)
{
	return iw_text_utf8_arena(&job->arena, job->path.p, job->path.len);
}

/* A decode that fails logs nothing here: the loader has logged what went wrong, and the job completes with no picture. */
static void thumb_work(iw_job* job)
{
	const iw_string path = job_path_utf8(job);
	if (path.p == NULL || !iw_load_path(&job->dib, path, &job->status, true, job->edge)) iw_dib_close(&job->dib);
}

static void load_work(iw_job* job)
{
	const iw_string path = job_path_utf8(job);
	if (path.p == NULL) return;
	job->loaded = iw_load_preview(&job->dib, path, &job->status, job->size, job->jpeg_scale == 0);
	if (!job->loaded)
	{
		iw_dib_close(&job->dib);
		return;
	}
	const SIZE pixels = iw_dib_size(&job->dib);
	const SIZE original = iw_dib_original_size(&job->dib);
	if (job->size.cx <= 0 || job->size.cy <= 0) return;

	const SIZE fit = job->jpeg_scale == 0 ? iw_fit_to_box(original, job->size) : job->size;
	SIZE mip = pixels;
	while (mip.cx != 1 || mip.cy != 1)
	{
		const SIZE half = {(mip.cx - 1) / 2 + 1, (mip.cy - 1) / 2 + 1};
		if (half.cx < fit.cx || half.cy < fit.cy) break;
		mip = half;
	}
	if (mip.cx != pixels.cx || mip.cy != pixels.cy) (void)iw_dib_scale_to(&job->dib, mip, &job->status, &job->source);
}

/* The result is job->dib, left closed when the scale is cancelled or cannot be made. */
static void scale_work(iw_job* job)
{
	(void)iw_dib_scale_to(&job->source, job->size, &job->status, &job->dib);
}

/* The whole picture is kept only when it fits the box; otherwise the copy is scaled to the box. */
static void cell_work(iw_job* job)
{
	iw_dib picture = {0};
	const iw_string path = job_path_utf8(job);
	if (path.p == NULL || !iw_load_path(&picture, path, &job->status, false, 0) || !iw_dib_is_open(&picture))
	{
		iw_dib_close(&picture);
		return;
	}
	job->source_size = iw_dib_size(&picture);
	if (job->source_size.cx <= job->size.cx && job->source_size.cy <= job->size.cy) iw_dib_attach(&job->dib, &picture);
	else (void)iw_dib_scale_to(&picture, iw_fit_to_box(job->source_size, job->size), &job->status, &job->dib);
	iw_dib_close(&picture);
}

/* A superseded watch queues nothing: its refresh would be refused, and would hold the shared pending flag meanwhile. */
static void dir_changed_post(const iw_job* watch)
{
	iw_job* change;
	if (iw_status_stale(&watch->status)) return;
	if (InterlockedExchange(&iw_app.items.watch_pending, 1) != 0) return;
	change = iw_job_acquire(IW_JOB_DIR_CHANGED, &iw_app.items.alive, &watch->status);
	/* With the pool full the flag is cleared, so the next change can queue the refresh. */
	if (change == NULL)
	{
		InterlockedExchange(&iw_app.items.watch_pending, 0);
		return;
	}
	change->generation = (uint32_t)watch->status.expected;
	iw_ui_push(change);
}

/* Cleared first, so that a change during the refresh can queue another one. */
static void dir_changed_complete(iw_job* job)
{
	InterlockedExchange(&iw_app.items.watch_pending, 0);
	iw_items_on_dir_changed(job);
}

/* The wake handle is waited on first: a folder that changes without pause must not keep a stop from getting through. */
static void watch_work(iw_job* job)
{
	HANDLE change;
	HANDLE handles[2];
	if (job->path.p == NULL || job->path.len == 0) return;
	change = FindFirstChangeNotificationW(job->path.p, FALSE,
	                                      FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
	                                          FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE |
	                                          FILE_NOTIFY_CHANGE_ATTRIBUTES);
	if (change == INVALID_HANDLE_VALUE || change == NULL)
	{
		iw_log_last_error(IW_STR("FindFirstChangeNotification"));
		return;
	}
	handles[0] = job->wake;
	handles[1] = change;
	for (;;)
	{
		const DWORD r = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
		if (r == WAIT_FAILED)
		{
			iw_log_last_error(IW_STR("WaitForMultipleObjects"));
			break;
		}
		if (r != WAIT_OBJECT_0 + 1) break;
		/* A stop that arrived with the change wins: nothing is posted. */
		if (WaitForSingleObject(job->wake, 0) == WAIT_OBJECT_0) break;
		const BOOL rearmed = FindNextChangeNotification(change);
		if (!rearmed) iw_log_last_error(IW_STR("FindNextChangeNotification"));
		dir_changed_post(job);
		if (!rearmed) break;
	}
	FindCloseChangeNotification(change);
}

void iw_job_work(iw_job* job)
{
	IW_CHECK(job->kind != IW_JOB_NONE);
	switch (job->kind)
	{
	case IW_JOB_THUMB: thumb_work(job); break;
	case IW_JOB_LOAD: load_work(job); break;
	case IW_JOB_SCALE: scale_work(job); break;
	case IW_JOB_CELL: cell_work(job); break;
	case IW_JOB_WATCH: watch_work(job); break;
	case IW_JOB_DIR_CHANGED:
	case IW_JOB_NONE: break;
	}
}

void iw_job_complete(iw_job* job)
{
	IW_CHECK(job->kind != IW_JOB_NONE);
	switch (job->kind)
	{
	/* Always called, stale or failed, so the thumbnail chain advances. The items module takes job->dib only when it is
	   open and the job is not stale. */
	case IW_JOB_THUMB: iw_items_on_thumb_complete(job); break;
	case IW_JOB_LOAD: iw_image_on_loaded(job); break;
	case IW_JOB_SCALE: iw_image_on_scaled(job); break;
	case IW_JOB_CELL: iw_image_on_cell_loaded(job); break;
	case IW_JOB_DIR_CHANGED: dir_changed_complete(job); break;
	case IW_JOB_WATCH:
	case IW_JOB_NONE: break;
	}
}

bool iw_status_stale(const iw_status* status)
{
	return status != NULL && status->order != NULL &&
	       InterlockedCompareExchange(status->order, 0, 0) != status->expected;
}

/* Progress is only reported: nothing reads it, so it is not kept. */
bool iw_status_report(const iw_status* status, int32_t done, int32_t total)
{
	(void)done;
	(void)total;
	return iw_status_stale(status);
}
