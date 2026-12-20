/* ImageWalker 2.0, 2.2 and 2.3 in C: threads, cancellation, work queues and posting from workers.

   The legacy releases run three worker threads beside the UI thread: the folder watcher, the thumbnail and search
   decoder, and the viewer's image loader. Each has an exit event and a lock, joins at exit with an infinite wait, and
   reports to the UI thread only by posting a message. This header holds the mechanisms: the threads, the locks and
   flags, the work queues of the legacy's workqueue.h (a queue of items with a waitable event, a worker thread that runs
   its items and hands them back, and the dispatch queue the UI thread drains), and the post. The protocol of each worker is
   in docs/design.md ("Threads"), implemented by the folder-model and codec packages. Implementations are in iw_work.c.

   Items and queues hold pointers, never ownership: an item is the poster's, in memory the poster keeps until its
   completion has run or the queue has dropped it. The queues link items through the item itself, so nothing is allocated
   per item. */

#ifndef IW_WORK_H
#define IW_WORK_H

#include "iw_base.h"
#include "iw_sys.h"

#include <stdbool.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- Locks, flags and generations ------------------------------------------------------------------------------------ */

/* A lock held by one of the program's objects. Nothing holds one across a shell call unless the protocol says so. An
   unready lock (never initialised) is ignored by iw_lock_free, so a zeroed state can be freed as it is. */
typedef struct iw_lock
{
	CRITICAL_SECTION cs;
	bool ready;
} iw_lock;

void iw_lock_init(iw_lock* lock);
void iw_lock_free(iw_lock* lock);
void iw_lock_enter(iw_lock* lock);
void iw_lock_leave(iw_lock* lock);

/* A flag written by one thread and read by another: cancel, stop, abort, the owner has gone. Set and read with interlocked
   operations. */
typedef struct iw_flag
{
	volatile LONG value;
} iw_flag;

void iw_flag_set(iw_flag* flag, bool on);
bool iw_flag_get(const iw_flag* flag);

/* A request counter. A worker's result carries the generation it was asked for, and is dropped when the counter has moved
   on. Incremented with an interlocked operation. */
typedef struct iw_generation
{
	volatile LONG value;
} iw_generation;

/* Advances the counter and returns the new generation. */
uint32_t iw_generation_next(iw_generation* g);
uint32_t iw_generation_current(const iw_generation* g);

/* ---- Threads ------------------------------------------------------------------------------------------------------ */

typedef void (*iw_thread_fn)(void* ctx);

/* One worker thread, started with _beginthreadex at the priority given (THREAD_PRIORITY_LOWEST for the folder workers,
   BELOW_NORMAL for the viewer, as the legacy releases set them). Each thread enters COM as a multi-threaded apartment. The
   thread runs fn until fn returns; fn checks iw_thread_exit_requested between steps. */
typedef struct iw_thread
{
	HANDLE thread;
	HANDLE exit_event; /* manual reset: signalled once, at exit */
	iw_thread_fn fn;
	void* ctx;
	int priority;
	iw_log_state* log; /* where a failure to start is written */
} iw_thread;

/* Starts the thread. Failure logs "Failed to start a worker thread" and returns IW_FAILED. */
iw_status iw_thread_start(iw_thread* thread, iw_log_state* log, iw_thread_fn fn, void* ctx, int priority);
void iw_thread_signal_exit(iw_thread* thread);
/* Waits without a time limit: a worker that never returns hangs the exit, as in the legacy releases. */
void iw_thread_join(iw_thread* thread);
bool iw_thread_exit_requested(const iw_thread* thread);

/* ---- Work items and queues --------------------------------------------------------------------------------------------- */

typedef struct iw_work_item iw_work_item;

/* The worker's part, run on the worker thread. A status other than IW_OK or IW_CANCELLED is logged as an error; the item
   goes back to the UI thread all the same. */
typedef iw_status (*iw_work_fn)(iw_work_item* item);
/* The UI thread's part, run when the item is drained from the dispatch queue. A failure is logged as an error and the
   queue goes on with the next item. */
typedef iw_status (*iw_complete_fn)(iw_work_item* item);

struct iw_work_item
{
	iw_work_fn work;         /* may be null */
	iw_complete_fn complete; /* may be null */
	const iw_flag*
		owner_gone;     /* set by the owner when it goes: the item is then dropped, not completed. Null: no owner */
	void* ctx;          /* for the owner's callbacks */
	iw_work_item* next; /* the queue's link while the item is queued */
};

/* A FIFO of items with a manual-reset event that is signalled while the queue has items, or once it is closed. A closed
   queue drops what it holds, refuses further pushes and leaves the event signalled, so every waiter wakes and keeps waking.
   Its failures are written to log. */
typedef struct iw_work_queue
{
	iw_lock lock;
	HANDLE ready;
	iw_work_item* head;
	iw_work_item* tail;
	size_t count;
	bool closed;
	iw_log_state* log;
} iw_work_queue;

/* Creates the queue's lock and event. False when the event cannot be created; the queue then cannot wake anyone. */
bool iw_work_queue_init(iw_work_queue* queue, iw_log_state* log);
/* Closes the queue and frees its lock and event. Safe on a queue that was never initialised. */
void iw_work_queue_free(iw_work_queue* queue);
/* False when the queue is closed. */
bool iw_work_queue_push(iw_work_queue* queue, iw_work_item* item);
/* The next item, or null without waiting when the queue is empty. */
iw_work_item* iw_work_queue_pop(iw_work_queue* queue);
/* Waits until an item arrives or the queue is closed; null then. */
iw_work_item* iw_work_queue_take(iw_work_queue* queue);
void iw_work_queue_close(iw_work_queue* queue);
bool iw_work_queue_closed(iw_work_queue* queue);
size_t iw_work_queue_size(iw_work_queue* queue);
HANDLE iw_work_queue_handle(iw_work_queue* queue);
/* Completes what is queued when the call starts, one item at a time, in order. An item whose owner has gone is dropped. */
void iw_work_queue_drain(iw_work_queue* queue);

/* A thread that runs items from its own queue until the queue closes, and hands each back to the UI queue when its work
   has run. Single use: a worker that was stopped cannot be started again. */
typedef struct iw_worker
{
	iw_work_queue queue; /* the items the worker runs, in order */
	iw_work_queue* ui;   /* the queue each finished item goes back to */
	iw_thread thread;
} iw_worker;

/* Starts the thread. ui is the queue the items return to; it must stay open while the worker runs. */
iw_status iw_worker_start(iw_worker* worker, iw_log_state* log, iw_work_queue* ui, int priority);
/* False once the worker is stopping. */
bool iw_worker_post(iw_worker* worker, iw_work_item* item);
/* Closes the worker's queue, which drops what it holds, and waits for the thread to end. */
void iw_worker_stop(iw_worker* worker);

/* ---- The workers of the application ------------------------------------------------------------------------------------- */

/* The three workers, the lock that guards the viewer's request it shares with the UI thread, and the UI queue the completions
   come back on. The folder's state has its own lock (iw_folder.h). Initialised once, before any worker starts. */
typedef struct iw_workers
{
	iw_thread folder_watch; /* FindFirstChangeNotification on the open folder: one refresh a second at most */
	iw_thread thumbnails;   /* the folder's thumbnails, and search results, one folder at a time */
	iw_thread viewer;       /* the picture shown: the latest request wins */
	iw_lock viewer_lock;    /* guards the viewer's single pending request */
	iw_work_queue ui;       /* completions of background work, drained on the UI thread */
	iw_log_state* log;
	bool ready;
} iw_workers;

/* Creates the lock and the UI queue. Calling it again does nothing. False when the queue's event cannot be created. */
bool iw_workers_init(iw_workers* workers, iw_log_state* log);
/* Signals every thread to stop, joins them, closes the UI queue and frees the lock. Called at exit, after the UI has
   stopped posting. Safe when the workers were never initialised. */
void iw_workers_stop(iw_workers* workers);

/* ---- Posting from a worker to the UI thread --------------------------------------------------------------------------- */

/* Posts to the UI thread. The message carries the two words given and nothing allocated for it (the publication rules in
   iw_app.h). Returns false when the post fails, or when the application is exiting: a block handed over with the message
   then still belongs to the poster, which frees it, and the UI never learns that the work ended, as the legacy releases
   accepted. */
bool iw_post_to_ui(HWND window, UINT message, WPARAM wparam, LPARAM lparam);

/* ---- Progress and cancellation for codec and file work ---------------------------------------------------------------- */

/* The callbacks a long operation polls between steps, on the thread that runs it. The UI's version pumps messages, as the
   legacy progress dialog did. */
typedef struct iw_progress
{
	void* ctx;
	bool (*cancelled)(void* ctx);
	void (*report)(void* ctx, uint32_t done, uint32_t total);
} iw_progress;

#ifdef __cplusplus
}
#endif

#endif
