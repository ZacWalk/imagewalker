// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: work off the UI thread and back to it - what the C++'s iw::work queues were, mirroring Diffractor's
// df_async.h. A task is a function and a payload of at most IW3_TASK_PAYLOAD bytes, copied at the post, so a post
// allocates nothing: pass keys, numbers and interned strings, and give a heap block to its task through an owned post,
// which releases it when the task will not run. Items sharing a queue never run at once: each queue is served in order
// by a strand of libdesktop's scheduler. iw3_ui_post brings a result back to the UI thread, and a parcel one the UI
// thread must hear. Tests run tasks inline or deferred. Implemented in app_workers.c.

#ifndef IW3_ASYNC_H
#define IW3_ASYNC_H

#include "iw3_base.h"

/* The queues: the C++'s iw::work::Queue. task is for batch work minutes long, which must not sit in front of a folder
   scan; tools for the search of the tools' folders; and tree for the folder tree's listings, so a slow or unreachable
   drive the tree opens never holds up the folder scan, nor a scan the tree. */
typedef enum iw3_queue
{
	IW3_QUEUE_IMAGE,
	IW3_QUEUE_THUMBNAIL,
	IW3_QUEUE_METADATA,
	IW3_QUEUE_FOLDER,
	IW3_QUEUE_SHELL,
	IW3_QUEUE_TASK,
	IW3_QUEUE_TOOLS,
	IW3_QUEUE_WEB,
	IW3_QUEUE_TREE
} iw3_queue;

enum
{
	IW3_QUEUE_COUNT = 9,
	/* The bytes a task's payload holds, copied at the post: sys's SYS_TASK_PAYLOAD. */
	IW3_TASK_PAYLOAD = 48
};

/* A task gets the posted bytes for the call. Copy them into a local object before reading a typed payload. A plain
   post's payload owns nothing. */
typedef void iw3_task_fn(dd_view_u8 payload);

typedef struct iw3_disposable_task
{
	iw3_task_fn* run;
	iw3_task_fn* discard;
} iw3_disposable_task;

/* A task that takes a block: it frees the block, or hands it on, before it returns. */
typedef void iw3_block_task_fn(void* block);

/* Frees a block whose task will not run, and undoes whatever its post set up - a hold, a counter, a batch - so a
   dropped task leaves nothing behind that its run would have settled. It runs on whichever thread finds that out - the
   poster's for a refusal - so it must be safe on any thread. It may make a plain iw3_ui_post whose payload owns nothing
   (to wake the UI thread), but never an owned post, so a release cannot start a chain of them. */
typedef void iw3_block_release_fn(void* block);

/* The bytes of x as a payload, refusing to compile when x is longer than IW3_TASK_PAYLOAD: every post names its payload
   this way, so a message that outgrows the payload fails the build rather than every post at run time. */
#define IW3_PAYLOAD(x) dd_view_of(&(x), sizeof(x) + 0u * sizeof(char[sizeof(x) <= IW3_TASK_PAYLOAD ? 1 : -1]))

/* Runs fn(payload) on queue's strand, after what was posted there before. payload is at most IW3_TASK_PAYLOAD bytes,
   copied now. DD_INVALID_ARGUMENT for a longer payload or a null fn; DD_LIMIT when the queue is full; DD_CANCELLED
   before iw3_async_start and once iw3_async_stop has begun (the task does not run: a block it was to take is still the
   caller's). Any thread. */
dd_status iw3_async_post(iw3_queue queue, iw3_task_fn* fn, dd_view_u8 payload);

/* Like iw3_async_post, but for a payload that owns resources. A successful post gives the resources to run or, if
   dropped without running, discard. The caller still owns them on refusal. task must have static lifetime. discard
   can run on any thread: release the resources without touching views or other UI-thread state. */
dd_status iw3_async_post_disposable(iw3_queue queue, const iw3_disposable_task* task, dd_view_u8 payload);

/* Runs fn(block) on queue's strand and gives it the block: whatever the answer, block is no longer the caller's, and
   the caller does not touch it after the call - what a refusal needs, it reads first. When the task will not run,
   release(block) runs instead: on this thread before the call returns on refusal, or on the thread that discards the
   accepted task during stop or a test's mode change. The answers are iw3_async_post's, and DD_INVALID_ARGUMENT for a
   null fn, block or release. Any thread. */
dd_status iw3_async_post_owned(iw3_queue queue, iw3_block_task_fn* fn, void* block, iw3_block_release_fn* release);

/* The tasks waiting on queue, not counting the one running. */
size_t iw3_async_waiting(iw3_queue queue);

/* Runs fn(payload) on the UI thread, from the loop, after the callback that is running returns: the C++'s foreground
   executor. The payload is at most IW3_TASK_PAYLOAD bytes, copied now. Until iw3_async_start first runs - the test
   program never runs it - a post with no main window waits for iw3_async_drain. When it fails the result is dropped:
   DD_NOT_FOUND when the main window is not open to receive it and no test mode is set, DD_LIMIT or DD_NO_MEMORY when
   the window's mailbox cannot take more. A block the payload carried is then the caller's to free, and state the UI
   completion would have reset - a pending flag, a count - is the caller's to settle. A heap block goes through
   iw3_ui_post_owned, and a completion the UI thread must hear through iw3_ui_post_parcel. Any thread. */
dd_status iw3_ui_post(iw3_task_fn* fn, dd_view_u8 payload);

/* iw3_ui_post for a payload that owns resources - a heap result, a retained reference: task->run gets it on the UI
   thread, or, when an accepted post is dropped without running - its window closing, the run ending, a test's mode
   change - task->discard releases it, on whichever thread drops it, touching no view or UI state. On refusal the
   resources and the state the completion would have settled are still the caller's, as with iw3_ui_post. task must
   have static lifetime. Any thread. */
dd_status iw3_ui_post_disposable(const iw3_disposable_task* task, dd_view_u8 payload);

/* Runs fn(block) on the UI thread and gives it the block, as iw3_async_post_owned does: when the post fails,
   release(block) runs on this thread before the call returns, and state the completion would have settled is still the
   caller's to settle. A deferred post a test's mode change drops is released, and so is one the main window's mailbox
   accepted but never handed over, on the loop's thread. The answers are iw3_ui_post's, and DD_INVALID_ARGUMENT for a null fn,
   block or release. Any thread. */
dd_status iw3_ui_post_owned(iw3_block_task_fn* fn, void* block, iw3_block_release_fn* release);

/* A completion the UI thread must hear - the result of something the user asked for, or a block handed back to its
   owner - where a refused post would strand whatever waits for it. The parcel is part of the block it delivers, which
   its function recovers from the parcel's address, so posting one allocates nothing and cannot fail. */
typedef struct iw3_ui_parcel iw3_ui_parcel;
typedef void iw3_ui_parcel_fn(iw3_ui_parcel* parcel);
struct iw3_ui_parcel
{
	iw3_ui_parcel_fn* fn;
	iw3_ui_parcel* parked_next; /* while it waits for iw3_ui_deliver_parked */
};

/* Runs fn(parcel) on the UI thread, exactly once: posted as iw3_ui_post posts, or, when the main window's mailbox
   refuses it - full, out of memory, or no window - parked for iw3_ui_deliver_parked, which the frame's tick calls.
   From the call on, the parcel and its block are fn's, and the parcel is not posted again before fn has begun. A parked
   parcel can arrive after posts made later, so fn checks that what it completes is still wanted, as any post's task
   does. A test mode's change parks a deferred parcel it drops, and the mailbox parks one it accepted but never handed
   over. What is still parked when the main window closes is not
   run: the process is ending. Any thread. */
void iw3_ui_post_parcel(iw3_ui_parcel* parcel, iw3_ui_parcel_fn* fn);

/* Runs the parcels parked when it is called, oldest first; one parked while they run waits for the next call. Answers
   how many ran. The frame's tick calls it, and so does iw3_async_drain. UI thread. */
size_t iw3_ui_deliver_parked(void);

/* How a UI post reaches the UI thread: iw3_ui_post hands libdesktop's mailbox (pf_post) a post of token
   IW3_POST_TOKEN_CALL - its payload the function and the caller's bytes - for the mailbox view, which app.c names when
   its main window opens (and clears, with null, when the window closes). That view's callback passes every
   UI_EV_POSTED of that token to iw3_async_deliver, which runs the function. */
enum
{
	IW3_POST_TOKEN_CALL = 0x49573343
};

struct ui_view;
void iw3_async_set_mailbox(struct ui_view* view);
void iw3_async_deliver(dd_view_u8 posted_payload);

/* Whether the calling thread is the UI thread: the one that runs the loop (pf_is_ui_thread), or in a test the one that
   called iw3_async_set_mode - but not inside a queue's task a test mode runs on that thread, where the answer is a
   worker's. */
bool iw3_is_ui_thread(void);

/* How tasks run. THREADS is the application's. A test chooses INLINE - posts run at once on the caller's thread - or
   DEFERRED - both queue them until iw3_async_drain. */
typedef enum iw3_async_mode
{
	IW3_ASYNC_THREADS,
	IW3_ASYNC_INLINE,
	IW3_ASYNC_DEFERRED
} iw3_async_mode;

/* Sets the mode; the calling thread becomes the UI thread for iw3_is_ui_thread while it is INLINE or DEFERRED. Any mode
   but DEFERRED drops what waits deferred, releasing the blocks owned posts gave their tasks and parking the parcels.
   Clears every refusal. */
void iw3_async_set_mode(iw3_async_mode mode);
iw3_async_mode iw3_async_mode_now(void);

/* In INLINE and DEFERRED modes, refuses posts to a queue with DD_LIMIT, as a full ring does, so a test can see what a
   refused post leaves behind; iw3_async_set_mode clears every refusal. */
void iw3_async_refuse_queue_for_tests(iw3_queue queue, bool refuse);

/* Likewise refuses UI posts, as a full mailbox does. */
void iw3_async_refuse_ui_for_tests(bool refuse);

/* In DEFERRED mode, runs what waits - queues' tasks and UI posts, in the order posted, including what they post - until
   none is left or max have run, then the parked parcels; answers how many ran. In THREADS mode it runs the UI posts
   held before iw3_async_start, on the UI thread pumps the loop once, then runs the parked parcels. */
size_t iw3_async_drain(size_t max);

/* The C++'s exit token: set by iw3_async_stop before the queues are stopped, polled by a work item that loops over
   several things, so a closed application waits for one of them rather than the whole batch. Any thread. */
bool iw3_async_exiting(void);

/* Starts the scheduler and the strands. Called once by app.c before anything posts. */
dd_status iw3_async_start(dd_error* error);

/* Requests exit, then stops each queue, dropping what is queued and waiting for the item running. A post racing it
   either lands before the queues close or answers DD_CANCELLED. Called once by app.c's stop, on the UI thread. */
void iw3_async_stop(void);

/* The queue's name as the C++ spelled it ("thumbnail"), for logs. */
dd_string iw3_queue_name(iw3_queue queue);

bool iw3_work_run_waiting(bool (*fn)(void* ctx), void* ctx);

#endif
