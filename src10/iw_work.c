#include "iw_app.h"

/* A slot's arena goes back to the first chunk it made, so a reused slot allocates nothing. */
#define IW_JOB_ARENA_CHUNK ((size_t)16 * 1024)

static iw_arena_mark job_arena_mark[IW_JOB_POOL];

static void release_jobs(iw_job** jobs, size_t count)
{
	for (size_t i = 0; i < count; ++i) iw_job_release(jobs[i]);
}

/* Makes a worker's lock and wake event unless it has been stopped; false when it can take no job. */
static bool worker_ready(iw_worker* worker)
{
	HANDLE wake;
	if (worker->lock_ready) return true;
	if (worker->closed) return false;
	wake = CreateEvent(NULL, TRUE, FALSE, NULL);
	if (wake == NULL) return false;
	InitializeCriticalSection(&worker->lock);
	worker->wake = wake;
	worker->lock_ready = true;
	return true;
}

static bool worker_is_closed(iw_worker* worker)
{
	bool closed;
	if (!worker->lock_ready) return worker->closed;
	EnterCriticalSection(&worker->lock);
	closed = worker->closed;
	LeaveCriticalSection(&worker->lock);
	return closed;
}

/* Closes the queue. The jobs it held are returned in dropped, for the caller to release outside the lock. */
static size_t worker_close(iw_worker* worker, iw_job** dropped)
{
	size_t count = 0;
	if (!worker->lock_ready)
	{
		worker->closed = true;
		return 0;
	}
	EnterCriticalSection(&worker->lock);
	if (!worker->closed)
	{
		worker->closed = true;
		count = worker->count;
		for (size_t i = 0; i < count; ++i) dropped[i] = worker->queue[(worker->head + i) % IW_JOB_POOL];
		worker->head = 0;
		worker->count = 0;
		SetEvent(worker->wake);
	}
	LeaveCriticalSection(&worker->lock);
	return count;
}

iw_job* iw_worker_pop(iw_worker* worker)
{
	iw_job* job = NULL;
	if (!worker->lock_ready) return NULL;
	EnterCriticalSection(&worker->lock);
	if (worker->count != 0)
	{
		job = worker->queue[worker->head];
		worker->head = (worker->head + 1) % IW_JOB_POOL;
		worker->count -= 1;
	}
	if (worker->count == 0 && !worker->closed) ResetEvent(worker->wake);
	LeaveCriticalSection(&worker->lock);
	return job;
}

/* Waits for the next job; null once the queue is closed. */
iw_job* iw_worker_take(iw_worker* worker)
{
	for (;;)
	{
		iw_job* job = iw_worker_pop(worker);
		if (job != NULL || worker_is_closed(worker)) return job;
		if (WaitForSingleObject(worker->wake, INFINITE) == WAIT_FAILED)
		{
			/* Closing ends the worker here: retrying a failed wait would spin it at full speed. */
			iw_job* dropped[IW_JOB_POOL];
			size_t count;
			iw_log_last_error(IW_STR("WaitForSingleObject (work queue)"));
			count = worker_close(worker, dropped);
			release_jobs(dropped, count);
			return NULL;
		}
	}
}

static DWORD WINAPI worker_thread(LPVOID param)
{
	iw_worker* worker = (iw_worker*)param;
	iw_job* job;
	iw_crash_install_for_thread();
	const HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
	for (job = iw_worker_take(worker); job != NULL; job = iw_worker_take(worker))
	{
		iw_job_work(job);
		iw_ui_push(job);
	}
	if (SUCCEEDED(hr)) CoUninitialize();
	return 0;
}

/* The UI queue's next finished job, or null when it is empty. */
static iw_job* ui_pop(void)
{
	iw_jobs* pool = &iw_app.jobs;
	iw_job* job = NULL;
	EnterCriticalSection(&pool->lock);
	if (pool->done_count != 0)
	{
		job = pool->done[pool->done_head];
		pool->done_head = (pool->done_head + 1) % IW_JOB_POOL;
		pool->done_count -= 1;
	}
	if (pool->done_count == 0 && !pool->closed) ResetEvent(pool->done_event);
	LeaveCriticalSection(&pool->lock);
	return job;
}

bool iw_jobs_init(void)
{
	iw_jobs* pool = &iw_app.jobs;
	if (pool->lock_ready) return pool->done_event != NULL;
	InitializeCriticalSection(&pool->lock);
	pool->lock_ready = true;
	pool->done_event = CreateEvent(NULL, TRUE, FALSE, NULL);
	if (pool->done_event == NULL) return false;
	for (size_t i = 0; i < IW_JOB_POOL; ++i)
	{
		iw_arena* arena = &pool->slots[i].arena;
		iw_arena_init_growable(arena, IW_JOB_ARENA_CHUNK);
		/* A zero-byte allocation makes the first chunk, so the mark names the memory every reset keeps. */
		if (iw_arena_alloc(arena, 0, 1) == NULL) return false;
		job_arena_mark[i] = iw_arena_save(arena);
	}
	return true;
}

iw_job* iw_job_acquire(iw_job_kind kind, const bool* alive, const iw_status* status)
{
	iw_jobs* pool = &iw_app.jobs;
	iw_status owner = {NULL, 0};
	iw_job* job = NULL;
	IW_CHECK(kind != IW_JOB_NONE);
	IW_CHECK(pool->lock_ready);
	if (status != NULL) owner = *status;
	EnterCriticalSection(&pool->lock);
	for (size_t i = 0; i < IW_JOB_POOL && job == NULL; ++i)
	{
		iw_job* slot = &pool->slots[i];
		if (slot->in_use) continue;
		iw_arena arena = slot->arena;
		*slot = (iw_job){.kind = kind, .in_use = true, .status = owner, .alive = alive, .arena = arena};
		iw_arena_restore(&slot->arena, job_arena_mark[i]);
		job = slot;
	}
	LeaveCriticalSection(&pool->lock);
	return job;
}

void iw_job_release(iw_job* job)
{
	iw_jobs* pool = &iw_app.jobs;
	EnterCriticalSection(&pool->lock);
	IW_CHECK(job->in_use);
	iw_dib_close(&job->dib);
	iw_dib_close(&job->source);
	job->in_use = false;
	job->kind = IW_JOB_NONE;
	LeaveCriticalSection(&pool->lock);
}

/* Reopens a worker that was closed or stopped: its queue is empty, and a pane created again gets a queue of its own. */
static void worker_reopen(iw_worker* worker)
{
	if (!worker->lock_ready)
	{
		worker->closed = false;
		return;
	}
	EnterCriticalSection(&worker->lock);
	worker->closed = false;
	LeaveCriticalSection(&worker->lock);
}

bool iw_worker_start(iw_worker* worker)
{
	if (worker->thread != NULL) return true;
	worker_reopen(worker);
	if (!worker_ready(worker)) return false;
	worker->thread = CreateThread(NULL, 0, worker_thread, worker, 0, NULL);
	return worker->thread != NULL;
}

bool iw_worker_post(iw_worker* worker, iw_job* job)
{
	bool queued = false;
	if (!worker_ready(worker)) return false;
	EnterCriticalSection(&worker->lock);
	if (!worker->closed && worker->count < IW_JOB_POOL)
	{
		worker->queue[(worker->head + worker->count) % IW_JOB_POOL] = job;
		worker->count += 1;
		SetEvent(worker->wake);
		queued = true;
	}
	LeaveCriticalSection(&worker->lock);
	return queued;
}

bool iw_worker_stopping(iw_worker* worker)
{
	return worker_is_closed(worker);
}

HANDLE iw_worker_wake(const iw_worker* worker)
{
	return worker->wake;
}

/* Closes the queue: it refuses pushes and releases the jobs it held. The wake event stays signalled. */
void iw_worker_close(iw_worker* worker)
{
	iw_job* dropped[IW_JOB_POOL];
	size_t count = worker_close(worker, dropped);
	release_jobs(dropped, count);
}

void iw_worker_stop(iw_worker* worker)
{
	iw_worker_close(worker);
	if (worker->thread != NULL)
	{
		WaitForSingleObject(worker->thread, INFINITE);
		CloseHandle(worker->thread);
		worker->thread = NULL;
	}
	if (worker->lock_ready)
	{
		DeleteCriticalSection(&worker->lock);
		worker->lock_ready = false;
	}
	if (worker->wake != NULL)
	{
		CloseHandle(worker->wake);
		worker->wake = NULL;
	}
}

void iw_ui_push(iw_job* job)
{
	iw_jobs* pool = &iw_app.jobs;
	bool queued = false;
	EnterCriticalSection(&pool->lock);
	if (!pool->closed)
	{
		IW_CHECK(pool->done_count < IW_JOB_POOL);
		pool->done[(pool->done_head + pool->done_count) % IW_JOB_POOL] = job;
		pool->done_count += 1;
		SetEvent(pool->done_event);
		queued = true;
	}
	LeaveCriticalSection(&pool->lock);
	/* A closed UI queue refuses the job, which is released here, on the worker that finished it. */
	if (!queued) iw_job_release(job);
}

void iw_ui_drain(void)
{
	iw_jobs* pool = &iw_app.jobs;
	size_t remaining;
	EnterCriticalSection(&pool->lock);
	remaining = pool->done_count;
	LeaveCriticalSection(&pool->lock);
	/* Bounded to what was queued when the drain began: a completion that queues another must not starve the loop. */
	for (; remaining != 0; --remaining)
	{
		iw_job* job = ui_pop();
		if (job == NULL) break;
		if (job->alive == NULL || *job->alive) iw_job_complete(job);
		iw_job_release(job);
	}
	iw_items_retry_refused();
	iw_image_retry_refused();
}

bool iw_ui_pending(void)
{
	iw_jobs* pool = &iw_app.jobs;
	bool pending = false;
	if (!pool->lock_ready) return false;
	EnterCriticalSection(&pool->lock);
	pending = pool->done_count != 0;
	LeaveCriticalSection(&pool->lock);
	return pending;
}

HANDLE iw_ui_handle(void)
{
	return iw_app.jobs.done_event;
}

void iw_ui_close(void)
{
	iw_jobs* pool = &iw_app.jobs;
	iw_job* dropped[IW_JOB_POOL];
	size_t count = 0;
	if (!pool->lock_ready) return;
	EnterCriticalSection(&pool->lock);
	if (!pool->closed)
	{
		pool->closed = true;
		count = pool->done_count;
		for (size_t i = 0; i < count; ++i) dropped[i] = pool->done[(pool->done_head + i) % IW_JOB_POOL];
		pool->done_head = 0;
		pool->done_count = 0;
		SetEvent(pool->done_event);
	}
	LeaveCriticalSection(&pool->lock);
	release_jobs(dropped, count);
}

DWORD iw_wait_message_or_handles(const HANDLE* handles, DWORD count, DWORD timeout)
{
	/* MWMO_INPUTAVAILABLE: a message already peeked but not removed still counts as new input, or the loop hangs. */
	const DWORD result = MsgWaitForMultipleObjectsEx(count, handles, timeout, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
	/* An invalid handle fails at once, and every caller loops on this, so pause rather than spin. */
	if (result == WAIT_FAILED) Sleep(10);
	return result;
}
