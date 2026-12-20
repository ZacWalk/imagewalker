/* ImageWalker 2.0, 2.2 and 2.3 in C: the viewer's loader thread and its requests (ViewModelImage.h's ShowImage, StopLoading, QueueLoad,
   LoadNext, StepImage, LoadImage and the CImageLoad record; AppThreadImage.h's loop). The latest request wins: ShowImage replaces the
   single pending slot and raises the stop flag, so a decode in progress stops and reports so. Every decode posts its completion, even
   one that failed or was stopped; the UI drops a completion whose generation has moved on. The request is one block, freed by whoever
   holds it; a completion whose post fails is freed here, as the poster owns it until the post succeeds. */

#include "iw_app.h"
#include "iw_folder.h"
#include "iw_image_pane.h"
#include "iw_ui.h"

#include "resource.h"

#include <string.h>
#include <windows.h>

/* The decode thread gives up on its eleventh consecutive wait failure (the legacy's `++nWaitFailures > 10`). */
#define LOADER_MAX_WAIT_FAILURES 10
/* The first chunk of the loader's arena. */
#define LOADER_ARENA_CHUNK (256u * 1024u)

static HANDLE loader_wake_event;
/* The request waiting for the decode thread (one slot: the latest request wins). Guarded by app.workers.viewer_lock. */
static iw_load_request* pending_request;
static uint32_t load_generation;
static iw_flag stop_loading;
static volatile LONG live_requests;

bool iw_loader_prepare(void)
{
	if (loader_wake_event == NULL) loader_wake_event = CreateEventW(NULL, FALSE, FALSE, NULL);
	return loader_wake_event != NULL;
}

iw_status iw_load_request_create(iw_load_request** out, iw_wstring path, int32_t item, int32_t start_item,
                                 int32_t direction, bool select_item)
{
	size_t path_bytes;
	size_t total;
	iw_load_request* request;

	*out = NULL;
	if (!iw_mul_size(path.len + 1, sizeof(wchar_t), &path_bytes) ||
	    !iw_add_size(sizeof(iw_load_request), path_bytes, &total))
		return IW_RESOURCE_LIMIT;

	/* One block: the request, then its path, which the request's own arena holds for good. */
	request = (iw_load_request*)iw_mem_alloc(total);
	if (request == NULL) return IW_RESOURCE_LIMIT;
	iw_arena_init(&request->arena,
	              iw_slice_u8_make((uint8_t*)request + sizeof(iw_load_request), total - sizeof(iw_load_request)));
	request->path = iw_arena_wstring(&request->arena, path);
	if (request->arena.failed)
	{
		iw_mem_free(request);
		return IW_RESOURCE_LIMIT;
	}
	request->generation = 0;
	request->item = item;
	request->start_item = start_item;
	request->direction = direction;
	request->select_item = select_item;
	request->stopped = false;
	request->loaded = false;
	request->upgrade = false;
	request->reduced = false;
	request->allow_reduced = false;
	request->preview_only = false;
	request->preview_target = (iw_size){0, 0};
	memset(&request->stamp, 0, sizeof request->stamp);
	iw_image_init(&request->image);
	iw_image_init(&request->mip);
	memset(&request->error, 0, sizeof request->error);
	InterlockedIncrement(&live_requests);
	*out = request;
	return IW_OK;
}

void iw_load_request_free(iw_load_request* request)
{
	if (request == NULL) return;
	iw_image_free(&request->image);
	iw_image_free(&request->mip);
	iw_mem_free(request);
	InterlockedDecrement(&live_requests);
}

size_t iw_load_requests_live(void)
{
	return (size_t)live_requests;
}

/* The status text: the release's "Loading %s" with the file's name in place of %s (the legacy's CString::Format). */
static void show_loading_status(iw_wstring path)
{
	wchar_t format[256];
	wchar_t text[600];
	iw_wslice storage;
	iw_wbuf line;
	iw_wstring fmt;
	size_t at;
	const int n = LoadStringW(app.ui.instance, IDS_FMT_LOADING, format, (int)(sizeof format / sizeof format[0]));
	const iw_wstring name = iw_path_file_name(path);

	fmt = n > 0 ? iw_wstring_make(format, (size_t)n) : IW_WSTR("Loading %s");
	storage.p = text;
	storage.len = sizeof text / sizeof text[0];
	line = iw_wbuf_make(storage);
	for (at = 0; at < fmt.len; ++at)
	{
		if (fmt.p[at] == L'%' && at + 1 < fmt.len && fmt.p[at + 1] == L's')
		{
			iw_wbuf_add(&line, name);
			++at;
		}
		else
		{
			iw_wbuf_add(&line, iw_wstring_sub(fmt, at, 1));
		}
	}
	iw_ui_set_status_text_text(iw_wbuf_text(&line));
}

void iw_loader_show(iw_load_request* request)
{
	iw_load_request* replaced;

	if (!request->upgrade) request->preview_target = iw_image_pane_preview_target(&request->allow_reduced);
	request->allow_reduced = request->allow_reduced && request->preview_target.cx > 0 && request->preview_target.cy > 0;
	if (!request->upgrade) show_loading_status(request->path);
	iw_lock_enter(&app.workers.viewer_lock);
	request->generation = ++load_generation;
	replaced = pending_request;
	pending_request = request;
	iw_flag_set(&stop_loading, true);
	iw_lock_leave(&app.workers.viewer_lock);

	if (replaced != NULL) iw_load_request_free(replaced);
	if (loader_wake_event != NULL) SetEvent(loader_wake_event);
}

void iw_loader_stop(void)
{
	iw_lock_enter(&app.workers.viewer_lock);
	++load_generation;
	iw_load_request* replaced = pending_request;
	pending_request = NULL;
	iw_flag_set(&stop_loading, true);
	iw_lock_leave(&app.workers.viewer_lock);
	iw_load_request_free(replaced);
}

uint32_t iw_loader_generation(void)
{
	iw_lock_enter(&app.workers.viewer_lock);
	const uint32_t current = load_generation;
	iw_lock_leave(&app.workers.viewer_lock);
	return current;
}

iw_load_request* iw_loader_next(const iw_load_request* done)
{
	iw_item item;
	size_t count;
	int32_t seek;
	iw_load_request* next = NULL;

	/* LoadNext: the walk stops when the step was stopped, is no longer current, produced a picture, or has no direction. */
	if (done->stopped || done->generation != iw_loader_generation() || done->loaded || done->direction == 0) return NULL;
	count = iw_folder_count(&app.folder);
	if (count == 0) return NULL;
	seek = done->item + done->direction;
	if (seek < 0) seek = (int32_t)count - 1;
	if (seek >= (int32_t)count) seek = 0;
	if (done->start_item == seek) return NULL;
	if (!iw_folder_item(&app.folder, (size_t)seek, &item)) return NULL;
	if (iw_load_request_create(&next, item.path, seek, done->start_item, done->direction, done->select_item) != IW_OK)
		return NULL;
	return next;
}

void iw_loader_step(int32_t step)
{
	const size_t count = iw_folder_count(&app.folder);
	int32_t seek;
	iw_item item;
	iw_load_request* request = NULL;

	if (count == 0) return;
	seek = iw_folder_focus(&app.folder) + step;
	if (seek < 0) seek = (int32_t)count - 1;
	if (seek >= (int32_t)count) seek = 0;
	if (!iw_folder_item(&app.folder, (size_t)seek, &item)) return;
	if (iw_load_request_create(&request, item.path, seek, seek, step, true) == IW_OK) iw_loader_show(request);
}

void iw_loader_load_item(int32_t item_index, bool select_item)
{
	iw_item item;
	iw_load_request* request = NULL;

	if (item_index < 0 || !iw_folder_item(&app.folder, (size_t)item_index, &item)) return;
	if (iw_load_request_create(&request, item.path, item_index, item_index, 0, select_item) == IW_OK)
		iw_loader_show(request);
}

/* The pending request, taken by the decode thread. The stop flag is cleared with it, under the same lock (PopInfo). */
static iw_load_request* take_pending(void)
{
	iw_load_request* request;
	iw_lock_enter(&app.workers.viewer_lock);
	request = pending_request;
	pending_request = NULL;
	if (request != NULL) iw_flag_set(&stop_loading, false);
	iw_lock_leave(&app.workers.viewer_lock);
	return request;
}

static bool decode_stop_requested(void* ctx)
{
	(void)ctx;
	return iw_flag_get(&stop_loading);
}

static void decode_report(void* ctx, uint32_t done, uint32_t total)
{
	(void)ctx;
	(void)done;
	(void)total;
}

static void build_mip(iw_load_request* request, iw_progress progress)
{
	const iw_image* src = &request->image;
	const iw_size target = request->preview_target;
	if (target.cx <= 0 || target.cy <= 0 || src->page_count != 1 || iw_progress_cancelled(&progress)) return;
	const iw_page* page = &src->pages[0];
	if (page->left != 0 || page->top != 0 || page->width != src->width || page->height != src->height ||
	    page->flags != 0 || iw_page_has_source_alpha(page))
		return;
	const iw_size fitted = iw_zoom_size(&(iw_zoom){.mode = IW_ZOOM_FIT}, (iw_size){page->width, page->height}, target,
	                                    target);
	int32_t width = page->width / 4;
	int32_t height = page->height / 4;
	if (width < fitted.cx || height < fitted.cy)
	{
		width = page->width / 2;
		height = page->height / 2;
	}
	if (width <= 0 || height <= 0 || width < fitted.cx || height < fitted.cy) return;
	iw_page level;
	iw_error error;
	if (iw_scale_page(page, width, height, 0, &request->mip.arena, &level, progress, &error) == IW_OK &&
	    iw_image_append_page(&request->mip, &level) == IW_OK)
		return;
	iw_image_free(&request->mip);
}

/* The decode of one request (CImageLoad::Load): the picture, then the file's stamp when a picture was read, then whether a stop
   interrupted it. */
static void decode_request(iw_load_request* request, iw_arena* scratch)
{
	iw_progress progress;
	iw_arena_mark mark = iw_arena_save(scratch);
	iw_status status;

	progress.ctx = NULL;
	progress.cancelled = decode_stop_requested;
	progress.report = decode_report;
	if (request->allow_reduced)
		request->reduced = iw_load_jpeg_preview(request->path, request->preview_target, progress, &request->image,
		                                        &request->stamp);
	request->loaded = request->reduced;
	if (!request->reduced && request->preview_only)
		iw_error_set(&request->error, IW_FAILED, "Could not refresh the reduced JPEG preview.");
	else if (!request->reduced && !decode_stop_requested(NULL))
	{
		iw_image_free(&request->image);
		status = iw_load_file(request->path, scratch, progress, &request->image, &request->error);
		request->loaded = status == IW_OK && request->image.page_count != 0;
		if (request->loaded)
		{
			(void)iw_file_stamp_take(&request->stamp, request->path, true);
			if (!request->upgrade) build_mip(request, progress);
		}
	}
	request->stopped = decode_stop_requested(NULL);
	iw_arena_restore(scratch, mark);
}

void iw_image_loader_run(void* ctx)
{
	iw_arena scratch;
	DWORD failures = 0;
	HANDLE wait_handles[2];

	(void)ctx;
	iw_arena_init_growable(&scratch, LOADER_ARENA_CHUNK);
	iw_log_info(&app.log, IW_WSTR("Decode And Scale thread started"));
	wait_handles[0] = loader_wake_event;
	wait_handles[1] = app.workers.viewer.exit_event;

	for (;;)
	{
		DWORD wait;
		iw_load_request* request;

		if (iw_thread_exit_requested(&app.workers.viewer)) break;
		wait = WaitForMultipleObjects(2, wait_handles, FALSE, INFINITE);
		if (wait == WAIT_FAILED)
		{
			iw_log_last_error(&app.log, IW_WSTR("WaitForMultipleObjects(image loader)"));
			if (++failures > LOADER_MAX_WAIT_FAILURES) break;
			Sleep(100);
			continue;
		}
		failures = 0;
		if (wait != WAIT_OBJECT_0 || iw_thread_exit_requested(&app.workers.viewer)) break;

		request = take_pending();
		if (request == NULL) continue;
		decode_request(request, &scratch);

		/* The completion is posted even when the decode failed: it is what clears the UI's pending state and drives the next request.
		   A post that fails is not handed over, so the request is freed here. */
		if (!iw_post_to_ui(app.ui.main, IW_WM_LOAD_COMPLETE, iw_publish_generation(request->generation),
		                   (LPARAM)request))
			iw_load_request_free(request);
	}

	/* A request still waiting at exit is never decoded, and is freed. */
	{
		iw_load_request* left = take_pending();
		if (left != NULL) iw_load_request_free(left);
	}
	iw_arena_free(&scratch);
}
