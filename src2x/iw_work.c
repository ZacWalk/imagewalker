/* ImageWalker 2.0, 2.2 and 2.3 in C: threads, locks, flags, work queues and posting from workers. The contract is iw_work.h.
   The queues are the legacy workqueue.h and UtilThreads.h, ported: an item is linked through itself, so nothing allocates
   per item, and a closed queue drops what it holds. */

#include "iw_work.h"

#include "iw_app.h"

#include <process.h>
#include <objbase.h>

static void work_log_error(iw_log_state* log, iw_wstring text)
{
	if (log != NULL) iw_log_error(log, text);
}

/* ---- Locks, flags and generations ----------------------------------------------------------------------------------- */

void iw_lock_init(iw_lock* lock)
{
	InitializeCriticalSection(&lock->cs);
	lock->ready = true;
}

void iw_lock_free(iw_lock* lock)
{
	if (lock->ready) DeleteCriticalSection(&lock->cs);
	lock->ready = false;
}

void iw_lock_enter(iw_lock* lock)
{
	IW_CHECK(lock->ready);
	EnterCriticalSection(&lock->cs);
}

void iw_lock_leave(iw_lock* lock)
{
	IW_CHECK(lock->ready);
	LeaveCriticalSection(&lock->cs);
}

void iw_flag_set(iw_flag* flag, bool on)
{
	InterlockedExchange(&flag->value, on ? 1 : 0);
}

bool iw_flag_get(const iw_flag* flag)
{
	return flag->value != 0;
}

uint32_t iw_generation_next(iw_generation* g)
{
	return (uint32_t)InterlockedIncrement(&g->value);
}

uint32_t iw_generation_current(const iw_generation* g)
{
	return (uint32_t)g->value;
}

/* ---- Threads -------------------------------------------------------------------------------------------------------- */

static UINT WINAPI iw_thread_main(void* arg)
{
	iw_thread* thread = arg;
	const HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
	if (thread->fn != NULL) thread->fn(thread->ctx);
	if (SUCCEEDED(hr)) CoUninitialize();
	return 0;
}

iw_status iw_thread_start(iw_thread* thread, iw_log_state* log, iw_thread_fn fn, void* ctx, int priority)
{
	thread->thread = NULL;
	thread->exit_event = NULL;
	thread->fn = fn;
	thread->ctx = ctx;
	thread->priority = priority;
	thread->log = log;
	thread->exit_event = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (thread->exit_event == NULL)
	{
		work_log_error(log, IW_WSTR("Failed to start a worker thread"));
		return IW_FAILED;
	}
	/* Created suspended, so the priority is set before the thread's first instruction. */
	const uintptr_t handle = _beginthreadex(NULL, 0, iw_thread_main, thread, CREATE_SUSPENDED, NULL);
	if (handle == 0)
	{
		CloseHandle(thread->exit_event);
		thread->exit_event = NULL;
		work_log_error(log, IW_WSTR("Failed to start a worker thread"));
		return IW_FAILED;
	}
	thread->thread = (HANDLE)handle;
	SetThreadPriority(thread->thread, priority);
	ResumeThread(thread->thread);
	return IW_OK;
}

void iw_thread_signal_exit(iw_thread* thread)
{
	if (thread->exit_event != NULL) SetEvent(thread->exit_event);
}

void iw_thread_join(iw_thread* thread)
{
	if (thread->thread != NULL)
	{
		WaitForSingleObject(thread->thread, INFINITE);
		CloseHandle(thread->thread);
		thread->thread = NULL;
	}
	if (thread->exit_event != NULL)
	{
		CloseHandle(thread->exit_event);
		thread->exit_event = NULL;
	}
}

bool iw_thread_exit_requested(const iw_thread* thread)
{
	return thread->exit_event != NULL && WaitForSingleObject(thread->exit_event, 0) == WAIT_OBJECT_0;
}

/* ---- Work items and queues ------------------------------------------------------------------------------------------ */

bool iw_work_queue_init(iw_work_queue* queue, iw_log_state* log)
{
	iw_lock_init(&queue->lock);
	queue->log = log;
	queue->head = NULL;
	queue->tail = NULL;
	queue->count = 0;
	queue->closed = false;
	queue->ready = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (queue->ready == NULL)
	{
		if (log != NULL) iw_log_last_error(log, IW_WSTR("Failed to create a work queue"));
		return false;
	}
	return true;
}

void iw_work_queue_close(iw_work_queue* queue)
{
	if (!queue->lock.ready) return;
	iw_lock_enter(&queue->lock);
	queue->closed = true;
	for (iw_work_item* item = queue->head; item != NULL;)
	{
		iw_work_item* next = item->next;
		item->next = NULL;
		item = next;
	}
	queue->head = NULL;
	queue->tail = NULL;
	queue->count = 0;
	if (queue->ready != NULL) SetEvent(queue->ready);
	iw_lock_leave(&queue->lock);
}

void iw_work_queue_free(iw_work_queue* queue)
{
	if (queue->lock.ready) iw_work_queue_close(queue);
	if (queue->ready != NULL)
	{
		CloseHandle(queue->ready);
		queue->ready = NULL;
	}
	iw_lock_free(&queue->lock);
}

bool iw_work_queue_push(iw_work_queue* queue, iw_work_item* item)
{
	bool pushed = false;
	iw_lock_enter(&queue->lock);
	if (!queue->closed)
	{
		item->next = NULL;
		if (queue->tail != NULL) queue->tail->next = item;
		else queue->head = item;
		queue->tail = item;
		++queue->count;
		SetEvent(queue->ready);
		pushed = true;
	}
	iw_lock_leave(&queue->lock);
	return pushed;
}

/* The event is signalled while the queue holds items or is closed, so a waiter sleeps only on an empty open queue. */
iw_work_item* iw_work_queue_pop(iw_work_queue* queue)
{
	iw_lock_enter(&queue->lock);
	iw_work_item* item = queue->head;
	if (item != NULL)
	{
		queue->head = item->next;
		if (queue->head == NULL) queue->tail = NULL;
		item->next = NULL;
		--queue->count;
		if (queue->head == NULL && !queue->closed) ResetEvent(queue->ready);
	}
	iw_lock_leave(&queue->lock);
	return item;
}

iw_work_item* iw_work_queue_take(iw_work_queue* queue)
{
	for (;;)
	{
		iw_work_item* item = iw_work_queue_pop(queue);
		if (item != NULL) return item;
		if (iw_work_queue_closed(queue)) return NULL;
		WaitForSingleObject(queue->ready, INFINITE);
	}
}

bool iw_work_queue_closed(iw_work_queue* queue)
{
	iw_lock_enter(&queue->lock);
	const bool closed = queue->closed;
	iw_lock_leave(&queue->lock);
	return closed;
}

size_t iw_work_queue_size(iw_work_queue* queue)
{
	iw_lock_enter(&queue->lock);
	const size_t count = queue->count;
	iw_lock_leave(&queue->lock);
	return count;
}

HANDLE iw_work_queue_handle(iw_work_queue* queue)
{
	return queue->ready;
}

void iw_work_queue_drain(iw_work_queue* queue)
{
	const size_t pending = iw_work_queue_size(queue);
	for (size_t i = 0; i < pending; ++i)
	{
		iw_work_item* item = iw_work_queue_pop(queue);
		if (item == NULL) return;
		if (item->owner_gone != NULL && iw_flag_get(item->owner_gone)) continue;
		if (item->complete == NULL) continue;
		const iw_status status = item->complete(item);
		if (status != IW_OK && status != IW_CANCELLED) work_log_error(queue->log, IW_WSTR("Background work failed"));
	}
}

/* ---- Workers -------------------------------------------------------------------------------------------------------- */

static void worker_run(void* ctx)
{
	iw_worker* worker = ctx;
	for (;;)
	{
		iw_work_item* item = iw_work_queue_take(&worker->queue);
		if (item == NULL) return;
		if (item->owner_gone != NULL && iw_flag_get(item->owner_gone)) continue;
		const iw_status status = item->work != NULL ? item->work(item) : IW_OK;
		if (status != IW_OK && status != IW_CANCELLED)
			work_log_error(worker->thread.log, IW_WSTR("Background work failed"));
		/* A refused push leaves the item with its poster, who frees it: the UI queue has closed. */
		iw_work_queue_push(worker->ui, item);
	}
}

iw_status iw_worker_start(iw_worker* worker, iw_log_state* log, iw_work_queue* ui, int priority)
{
	worker->ui = ui;
	if (!iw_work_queue_init(&worker->queue, log)) return IW_FAILED;
	return iw_thread_start(&worker->thread, log, worker_run, worker, priority);
}

bool iw_worker_post(iw_worker* worker, iw_work_item* item)
{
	return iw_work_queue_push(&worker->queue, item);
}

void iw_worker_stop(iw_worker* worker)
{
	iw_work_queue_close(&worker->queue);
	iw_thread_signal_exit(&worker->thread);
	iw_thread_join(&worker->thread);
	iw_work_queue_free(&worker->queue);
}

bool iw_workers_init(iw_workers* workers, iw_log_state* log)
{
	if (workers->ready) return true;
	workers->log = log;
	if (!workers->viewer_lock.ready) iw_lock_init(&workers->viewer_lock);
	workers->ready = iw_work_queue_init(&workers->ui, log);
	return workers->ready;
}

void iw_workers_stop(iw_workers* workers)
{
	iw_thread_signal_exit(&workers->folder_watch);
	iw_thread_signal_exit(&workers->thumbnails);
	iw_thread_signal_exit(&workers->viewer);
	iw_thread_join(&workers->folder_watch);
	iw_thread_join(&workers->thumbnails);
	iw_thread_join(&workers->viewer);
	iw_work_queue_free(&workers->ui);
	iw_lock_free(&workers->viewer_lock);
	workers->ready = false;
}

bool iw_post_to_ui(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (app.exiting || window == NULL) return false;
	return PostMessageW(window, message, wparam, lparam) != FALSE;
}
