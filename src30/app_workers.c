// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Background execution behind iw3_async.h. Starts the scheduler and serial strands for each of
// ImageWalker's nine queues, delivers UI posts via pf_post, releases the blocks of owned posts that never run, parks
// the parcels the UI thread must hear, and supports inline and deferred test modes.
// The serial queue model comes from Work.cpp; task planning and execution come from TaskModel.h and TaskRunner.cpp.

#include "iw3_async.h"
#include "view_list.h"

#include "libdesktop/platform/app.h"
#include "libdesktop/platform/post.h"
#include "libdesktop/sys/atomic.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/sync.h"
#include "libdesktop/sys/tasks.h"
#include "libdesktop/sys/thread.h"

#include <stdio.h>
#include <string.h>

enum
{
	IW3_QUEUE_RING_CAP = 512,
	IW3_DEFERRED_CAP = 2048,
	IW3_SCHEDULER_MAX_STRANDS = 16,
	IW3_POST_FN_BYTES = 8,
	IW3_POST_LEN_BYTES = 8,
	IW3_POST_HEADER_BYTES = IW3_POST_FN_BYTES + IW3_POST_LEN_BYTES
};

_Static_assert(sizeof(iw3_task_fn*) <= IW3_POST_FN_BYTES, "function pointer must fit in 8 bytes");
_Static_assert(IW3_POST_HEADER_BYTES + IW3_TASK_PAYLOAD <= PF_POST_PAYLOAD, "UI post must fit in PF_POST_PAYLOAD");
_Static_assert((size_t)IW3_TASK_PAYLOAD == (size_t)SYS_TASK_PAYLOAD, "task payload size must match sys_tasks");

typedef struct iw3_deferred_task
{
	bool is_ui;
	iw3_queue queue;
	iw3_task_fn* fn;
	iw3_task_fn* discard;
	uint32_t len;
	uint8_t payload[IW3_TASK_PAYLOAD];
} iw3_deferred_task;

typedef struct iw3_workers_state
{
	sys_tasks* scheduler;
	sys_queue queues[IW3_QUEUE_COUNT];
	sys_queue* queue_ptrs[IW3_QUEUE_COUNT];
	sys_task rings[IW3_QUEUE_COUNT][IW3_QUEUE_RING_CAP];
	sys_strand strands[IW3_QUEUE_COUNT];

	uintptr_t mailbox;  /* struct ui_view*, atomic */
	uint32_t mode;      /* iw3_async_mode, atomic */
	uint32_t stopping;  /* atomic */
	uint32_t pool_used; /* atomic: set by the first iw3_async_start, never cleared */
	/* The test modes' refusals (iw3_async_refuse_queue_for_tests, iw3_async_refuse_ui_for_tests): set and read on the
	   test's thread, cleared by iw3_async_set_mode. */
	bool refuse_in_tests[IW3_QUEUE_COUNT];
	bool refuse_ui_in_tests;
	/* How many queue tasks a test mode is running on the test's thread, which is the UI thread otherwise: inside one,
	   iw3_is_ui_thread answers false, as it would on a worker. Atomic. */
	uint32_t test_worker_depth;
	/* The parcels the mailbox refused, oldest first, linked through the parcels, for iw3_ui_deliver_parked. */
	sys_mutex parked_lock;
	iw3_ui_parcel* parked_first; /* under parked_lock */
	iw3_ui_parcel* parked_last;  /* under parked_lock */
	/* Held shared by every call that reaches the scheduler's queues and exclusively by start and stop, so a post that
	   raced iw3_async_stop finishes before the scheduler is freed, and one after it sees the pool closed. */
	sys_mutex pool_gate;
	bool started; /* under pool_gate */

	sys_mutex deferred_lock;
	uint64_t test_ui_thread_id;
	iw3_deferred_task deferred[IW3_DEFERRED_CAP];
	size_t deferred_head;
	size_t deferred_count;
} iw3_workers_state;

static iw3_workers_state state;

static const dd_string queue_names[IW3_QUEUE_COUNT] = {
	DD_STR("image"),     /* IW3_QUEUE_IMAGE */
	DD_STR("thumbnail"), /* IW3_QUEUE_THUMBNAIL */
	DD_STR("metadata"),  /* IW3_QUEUE_METADATA */
	DD_STR("folder"),    /* IW3_QUEUE_FOLDER */
	DD_STR("shell"),     /* IW3_QUEUE_SHELL */
	DD_STR("task"),      /* IW3_QUEUE_TASK */
	DD_STR("tools"),     /* IW3_QUEUE_TOOLS */
	DD_STR("web"),       /* IW3_QUEUE_WEB */
	DD_STR("tree")       /* IW3_QUEUE_TREE */
};

static bool is_valid_queue(iw3_queue queue)
{
	return (uint32_t)queue < (uint32_t)IW3_QUEUE_COUNT;
}

static void run_queue_fn(iw3_task_fn* fn, dd_view_u8 payload)
{
	if (fn == NULL)
	{
		return;
	}

	const iw3_async_mode mode = (iw3_async_mode)sys_atomic_load_u32(&state.mode);
	const bool in_test_mode = mode == IW3_ASYNC_INLINE || mode == IW3_ASYNC_DEFERRED;
	if (in_test_mode)
	{
		sys_atomic_add_u32(&state.test_worker_depth, 1u);
	}
	fn(payload);
	if (in_test_mode)
	{
		sys_atomic_add_u32(&state.test_worker_depth, 0u - 1u);
	}
}

static void run_queue_task(void* ctx, dd_view_u8 payload)
{
	run_queue_fn((iw3_task_fn*)(uintptr_t)ctx, payload);
}

static void run_queue_disposable(void* ctx, dd_view_u8 payload)
{
	const iw3_disposable_task* task = ctx;
	run_queue_fn(task->run, payload);
}

static void discard_queue_disposable(void* ctx, dd_view_u8 payload)
{
	const iw3_disposable_task* task = ctx;
	task->discard(payload);
}

/* ---- Owned posts --------------------------------------------------------------------------------------------- */

/* What an owned post's task carries: its function, the block it takes, and what frees the block if it never runs. */
typedef struct iw3_owned_post
{
	iw3_block_task_fn* fn;
	void* block;
	iw3_block_release_fn* release;
} iw3_owned_post;

/* The task of every owned post: gives the block to its function. */
static void run_owned(dd_view_u8 payload)
{
	iw3_owned_post post;
	memcpy(&post, payload.p, sizeof post);
	post.fn(post.block);
}

static void discard_owned(dd_view_u8 payload)
{
	iw3_owned_post post;
	memcpy(&post, payload.p, sizeof post);
	post.release(post.block);
}

static const iw3_disposable_task owned_task = {run_owned, discard_owned};

/* ---- Parcels ------------------------------------------------------------------------------------------------- */

/* The task of every parcel's post: runs the parcel its payload names. */
static void run_parcel(dd_view_u8 payload)
{
	iw3_ui_parcel* parcel = NULL;
	memcpy(&parcel, payload.p, sizeof parcel);
	parcel->fn(parcel);
}

/* Keeps a parcel the UI post would not take for iw3_ui_deliver_parked, after those parked before it. Any thread. */
static void park_parcel(iw3_ui_parcel* parcel)
{
	parcel->parked_next = NULL;
	sys_mutex_lock_exclusive(&state.parked_lock);
	if (state.parked_last != NULL)
	{
		state.parked_last->parked_next = parcel;
	}
	else
	{
		state.parked_first = parcel;
	}
	state.parked_last = parcel;
	sys_mutex_unlock_exclusive(&state.parked_lock);
}

/* For a task that will never run: releases the block an owned post's task carried, and parks a parcel's, which must
   still arrive. A plain task's payload owns nothing. */
static void release_dropped_ui(iw3_task_fn* fn, dd_view_u8 payload)
{
	if (fn == run_parcel && payload.p != NULL && payload.len == sizeof(iw3_ui_parcel*))
	{
		iw3_ui_parcel* parcel = NULL;
		memcpy(&parcel, payload.p, sizeof parcel);
		park_parcel(parcel);
		return;
	}
	if (fn != run_owned || payload.p == NULL || payload.len != sizeof(iw3_owned_post))
	{
		return;
	}
	discard_owned(payload);
}

/* A UI post the mailbox accepted but never handed over - its view not shown, or the run ending: an owned block goes
   back and a parcel is parked, as release_dropped_ui does for a task that will never run. The loop's thread. */
static void discard_ui_post(void* ctx, uint64_t token, dd_view_u8 posted)
{
	(void)token;
	if (posted.len < IW3_POST_HEADER_BYTES || posted.p == NULL)
	{
		return;
	}
	iw3_task_fn* fn = NULL;
	uint64_t len = 0;
	memcpy(&fn, posted.p, sizeof fn);
	memcpy(&len, posted.p + IW3_POST_FN_BYTES, sizeof len);
	if (fn == NULL || len > IW3_TASK_PAYLOAD || posted.len < IW3_POST_HEADER_BYTES + (size_t)len)
	{
		return;
	}
	const dd_view_u8 payload = {len > 0 ? posted.p + IW3_POST_HEADER_BYTES : NULL, (size_t)len};
	const iw3_disposable_task* task = (const iw3_disposable_task*)ctx;
	if (task != NULL)
	{
		task->discard(payload);
		return;
	}
	release_dropped_ui(fn, payload);
}

/* ---- Deferred test queue ------------------------------------------------------------------------------------- */

static dd_view_u8 deferred_payload(const iw3_deferred_task* item)
{
	const dd_view_u8 payload = {item->len > 0 ? item->payload : NULL, item->len};
	return payload;
}

/* Takes the oldest waiting task, of any queue or the UI, into out. */
static bool deferred_pop(iw3_deferred_task* out)
{
	bool found = false;
	sys_mutex_lock_exclusive(&state.deferred_lock);
	if (state.deferred_count > 0)
	{
		*out = state.deferred[state.deferred_head];
		state.deferred_head = (state.deferred_head + 1) % IW3_DEFERRED_CAP;
		state.deferred_count -= 1;
		found = true;
	}
	sys_mutex_unlock_exclusive(&state.deferred_lock);
	return found;
}

static dd_status deferred_push(bool is_ui, iw3_queue queue, iw3_task_fn* fn, iw3_task_fn* discard, dd_view_u8 payload)
{
	sys_mutex_lock_exclusive(&state.deferred_lock);

	if (state.deferred_count >= IW3_DEFERRED_CAP)
	{
		sys_mutex_unlock_exclusive(&state.deferred_lock);
		return DD_LIMIT;
	}

	const size_t tail = (state.deferred_head + state.deferred_count) % IW3_DEFERRED_CAP;
	iw3_deferred_task* slot = &state.deferred[tail];
	slot->is_ui = is_ui;
	slot->queue = queue;
	slot->fn = fn;
	slot->discard = discard;
	slot->len = (uint32_t)payload.len;
	if (payload.len > 0)
	{
		memcpy(slot->payload, payload.p, payload.len);
	}
	state.deferred_count += 1;

	sys_mutex_unlock_exclusive(&state.deferred_lock);
	return DD_OK;
}

static size_t deferred_waiting(iw3_queue queue)
{
	size_t n = 0;
	sys_mutex_lock_shared(&state.deferred_lock);
	for (size_t i = 0; i < state.deferred_count; i++)
	{
		const size_t idx = (state.deferred_head + i) % IW3_DEFERRED_CAP;
		if (!state.deferred[idx].is_ui && state.deferred[idx].queue == queue)
		{
			n += 1;
		}
	}
	sys_mutex_unlock_shared(&state.deferred_lock);
	return n;
}

/* ---- Public API ---------------------------------------------------------------------------------------------- */

/* Whether the queues take posts now, asked under pool_gate. */
static bool pool_open(void)
{
	return state.started && sys_atomic_load_u32(&state.stopping) == 0;
}

static dd_status post_internal(iw3_queue queue, iw3_task_fn* fn, const iw3_disposable_task* task, dd_view_u8 payload)
{
	if (!is_valid_queue(queue) || fn == NULL || payload.len > IW3_TASK_PAYLOAD)
	{
		return DD_INVALID_ARGUMENT;
	}
	if (payload.len > 0 && payload.p == NULL)
	{
		return DD_INVALID_ARGUMENT;
	}
	if (sys_atomic_load_u32(&state.stopping) != 0)
	{
		return DD_CANCELLED;
	}

	const iw3_async_mode mode = (iw3_async_mode)sys_atomic_load_u32(&state.mode);
	if ((mode == IW3_ASYNC_INLINE || mode == IW3_ASYNC_DEFERRED) && state.refuse_in_tests[queue])
	{
		return DD_LIMIT;
	}
	if (mode == IW3_ASYNC_INLINE)
	{
		run_queue_fn(fn, payload);
		return DD_OK;
	}
	if (mode == IW3_ASYNC_DEFERRED)
	{
		return deferred_push(false, queue, fn, task != NULL ? task->discard : NULL, payload);
	}

	dd_status st = DD_CANCELLED;
	sys_mutex_lock_shared(&state.pool_gate);
	if (pool_open())
	{
		st = task == NULL ? sys_queue_post(&state.queues[queue], run_queue_task, (void*)(uintptr_t)fn, payload)
		                  : sys_queue_post_owned(&state.queues[queue], run_queue_disposable, (void*)(uintptr_t)task,
		                                         payload, discard_queue_disposable);
	}
	sys_mutex_unlock_shared(&state.pool_gate);
	return st;
}

dd_status iw3_async_post(iw3_queue queue, iw3_task_fn* fn, dd_view_u8 payload)
{
	return post_internal(queue, fn, NULL, payload);
}

dd_status iw3_async_post_disposable(iw3_queue queue, const iw3_disposable_task* task, dd_view_u8 payload)
{
	if (task == NULL || task->discard == NULL)
	{
		return DD_INVALID_ARGUMENT;
	}
	return post_internal(queue, task->run, task, payload);
}

dd_status iw3_async_post_owned(iw3_queue queue, iw3_block_task_fn* fn, void* block, iw3_block_release_fn* release)
{
	if (!is_valid_queue(queue) || fn == NULL || block == NULL || release == NULL)
	{
		if (block != NULL && release != NULL)
		{
			release(block);
		}
		return DD_INVALID_ARGUMENT;
	}

	const iw3_owned_post post = {fn, block, release};
	const dd_status st = iw3_async_post_disposable(queue, &owned_task, IW3_PAYLOAD(post));
	if (st != DD_OK)
	{
		release(block);
	}
	return st;
}

size_t iw3_async_waiting(iw3_queue queue)
{
	if (!is_valid_queue(queue))
	{
		return 0;
	}

	const iw3_async_mode mode = (iw3_async_mode)sys_atomic_load_u32(&state.mode);
	if (mode == IW3_ASYNC_INLINE)
	{
		return 0;
	}
	if (mode == IW3_ASYNC_DEFERRED)
	{
		return deferred_waiting(queue);
	}

	size_t n = 0;
	sys_mutex_lock_shared(&state.pool_gate);
	if (pool_open())
	{
		n = sys_queue_size(&state.queues[queue]);
	}
	sys_mutex_unlock_shared(&state.pool_gate);
	return n;
}

static dd_status ui_post_internal(iw3_task_fn* fn, const iw3_disposable_task* task, dd_view_u8 payload)
{
	if (fn == NULL || payload.len > IW3_TASK_PAYLOAD)
	{
		return DD_INVALID_ARGUMENT;
	}
	if (payload.len > 0 && payload.p == NULL)
	{
		return DD_INVALID_ARGUMENT;
	}

	const iw3_async_mode mode = (iw3_async_mode)sys_atomic_load_u32(&state.mode);
	if ((mode == IW3_ASYNC_INLINE || mode == IW3_ASYNC_DEFERRED) && state.refuse_ui_in_tests)
	{
		return DD_LIMIT;
	}
	if (mode == IW3_ASYNC_INLINE)
	{
		/* A UI post a queue task makes inline runs as the UI thread would: iw3_is_ui_thread answers true inside it. */
		const uint32_t saved_depth = sys_atomic_exchange_u32(&state.test_worker_depth, 0u);
		fn(payload);
		sys_atomic_store_u32(&state.test_worker_depth, saved_depth);
		return DD_OK;
	}
	iw3_task_fn* const discard = task != NULL ? task->discard : NULL;
	if (mode == IW3_ASYNC_DEFERRED)
	{
		return deferred_push(true, IW3_QUEUE_IMAGE, fn, discard, payload);
	}

	struct ui_view* view = (struct ui_view*)sys_atomic_load_uptr(&state.mailbox);
	if (view == NULL)
	{
		/* The test program never starts the pool, and its posts wait for iw3_async_drain. Once the application has
		   started it, no window is left to take a result. */
		if (sys_atomic_load_u32(&state.pool_used) != 0)
		{
			return DD_NOT_FOUND;
		}
		return deferred_push(true, IW3_QUEUE_IMAGE, fn, discard, payload);
	}

	uint8_t packed[PF_POST_PAYLOAD];
	const uint64_t len = (uint64_t)payload.len;
	memcpy(packed, &fn, sizeof fn);
	memcpy(packed + IW3_POST_FN_BYTES, &len, sizeof len);
	if (payload.len > 0)
	{
		memcpy(packed + IW3_POST_HEADER_BYTES, payload.p, payload.len);
	}

	const dd_view_u8 posted = {packed, IW3_POST_HEADER_BYTES + payload.len};
	return pf_post_owned(view, IW3_POST_TOKEN_CALL, 0, posted, discard_ui_post, (void*)(uintptr_t)task);
}

dd_status iw3_ui_post(iw3_task_fn* fn, dd_view_u8 payload)
{
	return ui_post_internal(fn, NULL, payload);
}

dd_status iw3_ui_post_disposable(const iw3_disposable_task* task, dd_view_u8 payload)
{
	if (task == NULL || task->run == NULL || task->discard == NULL)
	{
		return DD_INVALID_ARGUMENT;
	}
	return ui_post_internal(task->run, task, payload);
}

dd_status iw3_ui_post_owned(iw3_block_task_fn* fn, void* block, iw3_block_release_fn* release)
{
	if (fn == NULL || block == NULL || release == NULL)
	{
		if (block != NULL && release != NULL)
		{
			release(block);
		}
		return DD_INVALID_ARGUMENT;
	}

	const iw3_owned_post post = {fn, block, release};
	const dd_status st = iw3_ui_post(run_owned, IW3_PAYLOAD(post));
	if (st != DD_OK)
	{
		release(block);
	}
	return st;
}

void iw3_ui_post_parcel(iw3_ui_parcel* parcel, iw3_ui_parcel_fn* fn)
{
	if (parcel == NULL || fn == NULL)
	{
		return;
	}
	parcel->fn = fn;
	parcel->parked_next = NULL;
	if (iw3_ui_post(run_parcel, IW3_PAYLOAD(parcel)) != DD_OK)
	{
		park_parcel(parcel);
	}
}

size_t iw3_ui_deliver_parked(void)
{
	sys_mutex_lock_exclusive(&state.parked_lock);
	iw3_ui_parcel* parcel = state.parked_first;
	state.parked_first = NULL;
	state.parked_last = NULL;
	sys_mutex_unlock_exclusive(&state.parked_lock);

	size_t ran = 0;
	while (parcel != NULL)
	{
		/* Read before the run: from then on the parcel is its function's, and may be posted again. */
		iw3_ui_parcel* next = parcel->parked_next;
		parcel->parked_next = NULL;
		parcel->fn(parcel);
		parcel = next;
		ran += 1;
	}
	return ran;
}

void iw3_async_set_mailbox(struct ui_view* view)
{
	sys_atomic_store_uptr(&state.mailbox, (uintptr_t)view);
}

void iw3_async_deliver(dd_view_u8 posted_payload)
{
	if (posted_payload.len < IW3_POST_HEADER_BYTES || posted_payload.p == NULL)
	{
		return;
	}

	iw3_task_fn* fn = NULL;
	uint64_t len = 0;
	memcpy(&fn, posted_payload.p, sizeof fn);
	memcpy(&len, posted_payload.p + IW3_POST_FN_BYTES, sizeof len);

	if (fn == NULL || len > IW3_TASK_PAYLOAD || posted_payload.len < IW3_POST_HEADER_BYTES + (size_t)len)
	{
		return;
	}

	const dd_view_u8 payload = {len > 0 ? posted_payload.p + IW3_POST_HEADER_BYTES : NULL, (size_t)len};
	fn(payload);
}

bool iw3_is_ui_thread(void)
{
	const iw3_async_mode mode = (iw3_async_mode)sys_atomic_load_u32(&state.mode);
	if (mode == IW3_ASYNC_INLINE || mode == IW3_ASYNC_DEFERRED)
	{
		if (sys_atomic_load_u32(&state.test_worker_depth) > 0u)
		{
			return false;
		}
		sys_mutex_lock_shared(&state.deferred_lock);
		const uint64_t ui_id = state.test_ui_thread_id;
		sys_mutex_unlock_shared(&state.deferred_lock);
		return sys_thread_id() == ui_id;
	}
	return pf_is_ui_thread();
}

void iw3_async_set_mode(iw3_async_mode mode)
{
	sys_mutex_lock_exclusive(&state.deferred_lock);
	state.test_ui_thread_id = sys_thread_id();
	sys_atomic_store_u32(&state.test_worker_depth, 0u);
	sys_mutex_unlock_exclusive(&state.deferred_lock);
	if (mode != IW3_ASYNC_DEFERRED)
	{
		/* What waits will never run: one task at a time, its block released outside the lock, which
		   iw3_is_ui_thread takes. */
		iw3_deferred_task dropped;
		while (deferred_pop(&dropped))
		{
			if (dropped.discard != NULL)
			{
				dropped.discard(deferred_payload(&dropped));
			}
			else if (dropped.is_ui)
			{
				release_dropped_ui(dropped.fn, deferred_payload(&dropped));
			}
		}
	}
	/* A test that refused a queue and stopped early leaves the next test none refused. */
	memset(state.refuse_in_tests, 0, sizeof state.refuse_in_tests);
	state.refuse_ui_in_tests = false;
	sys_atomic_store_u32(&state.mode, (uint32_t)mode);
}

iw3_async_mode iw3_async_mode_now(void)
{
	return (iw3_async_mode)sys_atomic_load_u32(&state.mode);
}

void iw3_async_refuse_queue_for_tests(iw3_queue queue, bool refuse)
{
	if (is_valid_queue(queue))
	{
		state.refuse_in_tests[queue] = refuse;
	}
}

void iw3_async_refuse_ui_for_tests(bool refuse)
{
	state.refuse_ui_in_tests = refuse;
}

size_t iw3_async_drain(size_t max)
{
	const iw3_async_mode mode = (iw3_async_mode)sys_atomic_load_u32(&state.mode);
	size_t ran = 0;
	iw3_deferred_task item;
	while (ran < max && deferred_pop(&item))
	{
		const dd_view_u8 payload = deferred_payload(&item);
		if (item.is_ui)
		{
			if (item.fn != NULL)
			{
				item.fn(payload);
			}
		}
		else
		{
			run_queue_fn(item.fn, payload);
		}
		ran += 1;
	}

	if (mode == IW3_ASYNC_THREADS && iw3_is_ui_thread() && pf_is_running())
	{
		(void)pf_pump(0);
	}

	return ran + iw3_ui_deliver_parked();
}

bool iw3_async_exiting(void)
{
	return sys_atomic_load_u32(&state.stopping) != 0;
}

static sys_priority queue_priority(iw3_queue q)
{
	switch (q)
	{
	case IW3_QUEUE_IMAGE: return SYS_PRIORITY_INTERACTIVE;
	case IW3_QUEUE_THUMBNAIL:
	case IW3_QUEUE_METADATA:
	case IW3_QUEUE_FOLDER:
	case IW3_QUEUE_SHELL:
	case IW3_QUEUE_TREE: return SYS_PRIORITY_NORMAL;
	case IW3_QUEUE_TASK:
	case IW3_QUEUE_TOOLS:
	case IW3_QUEUE_WEB: return SYS_PRIORITY_BACKGROUND;
	}
	return SYS_PRIORITY_NORMAL;
}

dd_status iw3_async_start(dd_error* error)
{
	if (state.started)
	{
		return DD_EXISTS;
	}

	sys_atomic_store_u32(&state.pool_used, 1);
	sys_atomic_store_u32(&state.stopping, 0);

	const sys_tasks_config cfg = {8u, IW3_SCHEDULER_MAX_STRANDS};
	dd_status st = sys_tasks_create(&cfg, iw3_alloc(), &state.scheduler, error);
	if (st != DD_OK)
	{
		return st;
	}

	for (size_t i = 0; i < IW3_QUEUE_COUNT; i++)
	{
		const sys_task_slice slice = {state.rings[i], IW3_QUEUE_RING_CAP};
		sys_queue_init(&state.queues[i], state.scheduler, slice);

		state.queue_ptrs[i] = &state.queues[i];
		const sys_queue_list list = {&state.queue_ptrs[i], 1};
		const sys_strand_options opts = {queue_priority((iw3_queue)i), 1u, NULL, NULL};
		st = sys_strand_start(state.scheduler, list, &opts, &state.strands[i]);
		if (st != DD_OK)
		{
			iw3_async_stop();
			return st;
		}
	}

	sys_mutex_lock_exclusive(&state.pool_gate);
	state.started = true;
	sys_mutex_unlock_exclusive(&state.pool_gate);
	return DD_OK;
}

void iw3_async_stop(void)
{
	/* Taken exclusively, the gate waits for the posts in flight; any later one sees stopping and is refused. stopping
	   stays set, for iw3_async_exiting, until a start. */
	sys_mutex_lock_exclusive(&state.pool_gate);
	sys_atomic_store_u32(&state.stopping, 1);
	sys_mutex_unlock_exclusive(&state.pool_gate);

	for (size_t i = 0; i < IW3_QUEUE_COUNT; i++)
	{
		if (state.strands[i].started)
		{
			sys_strand_stop(&state.strands[i]);
		}
		sys_queue_close(&state.queues[i]);
	}

	if (state.scheduler != NULL)
	{
		sys_tasks_destroy(state.scheduler, iw3_alloc());
		state.scheduler = NULL;
	}
	memset(state.strands, 0, sizeof state.strands);
	memset(state.queues, 0, sizeof state.queues);
	memset(state.queue_ptrs, 0, sizeof state.queue_ptrs);

	sys_mutex_lock_exclusive(&state.pool_gate);
	state.started = false;
	sys_mutex_unlock_exclusive(&state.pool_gate);
}

dd_string iw3_queue_name(iw3_queue queue)
{
	if (!is_valid_queue(queue))
	{
		return iw3_cs("unknown");
	}
	return queue_names[queue];
}

typedef struct iw3_waiting_work
{
	bool (*fn)(void* ctx);
	void* ctx;
	bool result;
	sys_event done;
} iw3_waiting_work;

static void waiting_work_thread(void* arg)
{
	iw3_waiting_work* w = (iw3_waiting_work*)arg;
	w->result = w->fn(w->ctx);
	sys_event_set(&w->done);
}

bool iw3_work_run_waiting(bool (*fn)(void* ctx), void* ctx)
{
	if (fn == NULL)
	{
		return false;
	}
	if (iw3_async_mode_now() == IW3_ASYNC_INLINE)
	{
		return fn(ctx);
	}

	iw3_waiting_work w;
	memset(&w, 0, sizeof w);
	w.fn = fn;
	w.ctx = ctx;
	if (sys_event_init(&w.done, true, false, NULL) != DD_OK)
	{
		return false;
	}

	sys_thread thread;
	memset(&thread, 0, sizeof thread);
	if (sys_thread_start(&thread, waiting_work_thread, &w, NULL) != DD_OK)
	{
		sys_event_destroy(&w.done);
		return false;
	}

	while (sys_event_wait(&w.done, 10) == DD_TIMEOUT)
	{
		if (iw3_is_ui_thread() && pf_is_running())
		{
			(void)pf_pump(0);
		}
	}

	sys_thread_join(&thread);
	sys_event_destroy(&w.done);
	return w.result;
}

/* ---- TaskModel & TaskRunner ---------------------------------------------------------------------------------- */

enum
{
	IW3_SHARED_RUNNER_JOB = IW3_SHARED_FIRST_MODULE + 15
};

void iw3_task_plan_init(iw3_task_plan* plan)
{
	memset(plan, 0, sizeof *plan);
	iw3_array_init(&plan->rows, sizeof(iw3_task_row));
}

void iw3_task_plan_free(iw3_task_plan* plan)
{
	if (plan == NULL)
	{
		return;
	}
	for (size_t i = 0; i < plan->rows.count; ++i)
	{
		iw3_task_row* r = (iw3_task_row*)iw3_array_at(&plan->rows, i);
		iw3_array_free(&r->sidecars);
		if (r->context != NULL)
		{
			iw3_shared_release(r->context);
			r->context = NULL;
		}
	}
	iw3_array_free(&plan->rows);
}

dd_status iw3_task_plan_copy(iw3_task_plan* dst, const iw3_task_plan* src)
{
	iw3_task_plan_init(dst);
	dst->generation = src->generation;
	iw3_text_copy(dd_slice_of(dst->block_reason, sizeof dst->block_reason), iw3_cs(src->block_reason));
	dst->collisions = src->collisions;
	dst->replacements = src->replacements;
	dst->skips = src->skips;
	iw3_text_copy(dd_slice_of(dst->completion_error, sizeof dst->completion_error), iw3_cs(src->completion_error));
	dst->collision_skips = src->collision_skips;
	dst->renames = src->renames;

	if (iw3_array_reserve(&dst->rows, src->rows.count) != DD_OK)
	{
		return DD_NO_MEMORY;
	}
	for (size_t i = 0; i < src->rows.count; ++i)
	{
		const iw3_task_row* sr = (const iw3_task_row*)iw3_array_at(&src->rows, i);
		iw3_task_row* dr = (iw3_task_row*)iw3_array_push(&dst->rows);
		if (dr == NULL)
		{
			iw3_task_plan_free(dst);
			return DD_NO_MEMORY;
		}
		*dr = *sr;
		iw3_array_init(&dr->sidecars, sizeof(dd_string));
		if (iw3_array_copy(&dr->sidecars, &sr->sidecars) != DD_OK)
		{
			dr->context = NULL;
			iw3_task_plan_free(dst);
			return DD_NO_MEMORY;
		}
		if (dr->context != NULL)
		{
			iw3_shared_retain(dr->context);
		}
	}
	return DD_OK;
}

size_t iw3_task_plan_count(const iw3_task_plan* plan, iw3_row_state state_val)
{
	if (plan == NULL)
	{
		return 0;
	}
	size_t count = 0;
	for (size_t i = 0; i < plan->rows.count; ++i)
	{
		const iw3_task_row* r = (const iw3_task_row*)iw3_array_at(&plan->rows, i);
		if (r->state == state_val)
		{
			count += 1;
		}
	}
	return count;
}

static dd_string lexically_normalize_path(dd_string path, dd_slice_u8 out)
{
	if (path.len == 0 || out.len == 0)
	{
		return iw3_string_empty();
	}
	const char sep = (char)iw3_path_separator();
	size_t i = 0;
	size_t w = 0;
	/* Preserve drive prefix (e.g. C:\) or UNC/leading slashes */
	if (path.len >= 2 && path.p[1] == ':')
	{
		if (w + 2 > out.len)
		{
			return path;
		}
		out.p[w++] = path.p[0];
		out.p[w++] = ':';
		i = 2;
		if (i < path.len && (path.p[i] == '\\' || path.p[i] == '/'))
		{
			if (w + 1 > out.len)
			{
				return path;
			}
			out.p[w++] = (uint8_t)sep;
			while (i < path.len && (path.p[i] == '\\' || path.p[i] == '/'))
			{
				++i;
			}
		}
	}
	else if (path.p[0] == '\\' || path.p[0] == '/')
	{
		const bool unc = path.len >= 2 && (path.p[1] == '\\' || path.p[1] == '/');
		if (w + (unc ? 2u : 1u) > out.len)
		{
			return path;
		}
		out.p[w++] = (uint8_t)sep;
		if (unc)
		{
			out.p[w++] = (uint8_t)sep;
		}
		while (i < path.len && (path.p[i] == '\\' || path.p[i] == '/'))
		{
			++i;
		}
	}

	const size_t root_len = w;
	while (i < path.len)
	{
		while (i < path.len && (path.p[i] == '\\' || path.p[i] == '/'))
		{
			++i;
		}
		if (i >= path.len)
		{
			break;
		}
		const size_t start = i;
		while (i < path.len && path.p[i] != '\\' && path.p[i] != '/')
		{
			++i;
		}
		const size_t len = i - start;
		if (len == 1 && path.p[start] == '.')
		{
			continue;
		}
		if (len == 2 && path.p[start] == '.' && path.p[start + 1] == '.')
		{
			if (w > root_len)
			{
				size_t cut = w;
				while (cut > root_len && out.p[cut - 1] != (uint8_t)sep)
				{
					--cut;
				}
				w = cut > root_len ? cut - 1 : root_len;
				continue;
			}
			if (root_len > 0)
			{
				continue;
			}
		}
		if (w > root_len)
		{
			if (w + 1 > out.len)
			{
				return path;
			}
			out.p[w++] = (uint8_t)sep;
		}
		if (w + len > out.len)
		{
			return path;
		}
		memcpy(out.p + w, path.p + start, len);
		w += len;
	}
	return dd_string_make(out.p, w);
}

static uint64_t path_identity_hash(dd_string path)
{
	uint8_t norm_buf[IW3_PATH_CAP];
	const dd_string norm = lexically_normalize_path(path, dd_slice_of(norm_buf, sizeof norm_buf));
	uint8_t buf[1024];
	dd_arena arena;
	dd_arena_init(&arena, dd_slice_of(buf, sizeof buf));
	dd_string key = norm;
	if (sys_path_key(norm, &arena, &key) == DD_OK && key.len > 0)
	{
		return iw3_hash_string(key);
	}
	return iw3_hash_string_nocase(norm);
}

dd_string iw3_duplicate_destination(const iw3_task_plan* plan)
{
	if (plan == NULL)
	{
		return iw3_string_empty();
	}
	iw3_hash claimed;
	iw3_hash_init(&claimed);
	dd_string dup = iw3_string_empty();
	for (size_t i = 0; i < plan->rows.count; ++i)
	{
		const iw3_task_row* row = (const iw3_task_row*)iw3_array_at(&plan->rows, i);
		if (!iw3_row_writes(row))
		{
			continue;
		}
		uint64_t key = path_identity_hash(row->destination);
		if (iw3_hash_get(&claimed, key, NULL))
		{
			dup = row->destination;
			break;
		}
		(void)iw3_hash_put(&claimed, key, 1);
	}
	iw3_hash_free(&claimed);
	return dup;
}

bool iw3_block_duplicate_destinations(iw3_task_plan* plan)
{
	dd_string dup = iw3_duplicate_destination(plan);
	if (dup.len == 0)
	{
		return false;
	}
	dd_string name = sys_path_file_name(dup);
	snprintf(plan->block_reason, sizeof plan->block_reason, "Two items would be written to %.*s.", (int)name.len,
	         (const char*)name.p);
	return true;
}

typedef struct taken_ctx
{
	iw3_occupied_fn occupied;
	void* occupied_ctx;
	const iw3_hash* claimed;
} taken_ctx;

static bool anything_taken_fn(void* ctx_ptr, dd_string path)
{
	const taken_ctx* ctx = (const taken_ctx*)ctx_ptr;
	if (ctx->occupied != NULL && ctx->occupied(ctx->occupied_ctx, path))
	{
		return true;
	}
	return iw3_hash_get(ctx->claimed, path_identity_hash(path), NULL);
}

void iw3_resolve_collisions(iw3_task_plan* plan, iw3_collision_policy policy, iw3_occupied_fn occupied,
                            void* occupied_ctx, iw3_unique_fn unique, void* unique_ctx)
{
	if (plan == NULL)
	{
		return;
	}
	plan->collisions = 0;
	plan->replacements = 0;
	plan->skips = 0;
	plan->collision_skips = 0;
	plan->renames = 0;
	plan->block_reason[0] = '\0';

	iw3_hash claimed;
	iw3_hash_init(&claimed);
	taken_ctx tctx = {occupied, occupied_ctx, &claimed};

	size_t blocked = 0;
	for (size_t i = 0; i < plan->rows.count; ++i)
	{
		iw3_task_row* row = (iw3_task_row*)iw3_array_at(&plan->rows, i);
		if (row->state == IW3_ROW_BLOCKED)
		{
			blocked += 1;
			continue;
		}
		if (row->state == IW3_ROW_SKIPPED)
		{
			plan->skips += 1;
			continue;
		}
		row->detail[0] = '\0';
		row->replace = false;
		if (row->destination.len == 0)
		{
			row->state = IW3_ROW_BLOCKED;
			iw3_text_copy(dd_slice_of(row->change, sizeof row->change), iw3_cs("No destination"));
			blocked += 1;
			continue;
		}

		uint64_t dest_key = path_identity_hash(row->destination);
		bool on_disk = occupied != NULL && occupied(occupied_ctx, row->destination);
		bool taken = iw3_hash_get(&claimed, dest_key, NULL);
		if (!on_disk && !taken)
		{
			row->state = IW3_ROW_READY;
			(void)iw3_hash_put(&claimed, dest_key, 1);
			continue;
		}

		plan->collisions += 1;
		switch (policy)
		{
		case IW3_COLLISION_SKIP:
			row->state = IW3_ROW_SKIPPED;
			iw3_text_copy(dd_slice_of(row->change, sizeof row->change),
			              iw3_cs(taken ? "Skip - another item claims this name" : "Skip - destination exists"));
			plan->skips += 1;
			plan->collision_skips += 1;
			break;

		case IW3_COLLISION_AUTO_RENAME:
		{
			char free_buf[IW3_PATH_CAP];
			dd_string free_path = unique != NULL ? unique(unique_ctx, row->destination, anything_taken_fn, &tctx,
			                                              dd_slice_of(free_buf, sizeof free_buf))
			                                     : iw3_string_empty();
			if (free_path.len == 0 || anything_taken_fn(&tctx, free_path))
			{
				row->state = IW3_ROW_BLOCKED;
				iw3_text_copy(dd_slice_of(row->change, sizeof row->change), iw3_cs("No free name"));
				blocked += 1;
				break;
			}
			row->destination = iw3_intern(free_path);
			row->state = IW3_ROW_READY;
			dd_string fname = sys_path_file_name(row->destination);
			snprintf(row->change, sizeof row->change, "Renamed to %.*s", (int)fname.len, (const char*)fname.p);
			(void)iw3_hash_put(&claimed, path_identity_hash(row->destination), 1);
			plan->renames += 1;
			break;
		}

		case IW3_COLLISION_REPLACE:
			if (taken)
			{
				row->state = IW3_ROW_BLOCKED;
				iw3_text_copy(dd_slice_of(row->change, sizeof row->change), iw3_cs("Two items claim this name"));
				blocked += 1;
				break;
			}
			row->state = IW3_ROW_READY;
			iw3_text_copy(dd_slice_of(row->change, sizeof row->change), iw3_cs("Replace"));
			row->replace = true;
			plan->replacements += 1;
			(void)iw3_hash_put(&claimed, dest_key, 1);
			break;

		case IW3_COLLISION_BLOCK:
			row->state = IW3_ROW_BLOCKED;
			iw3_text_copy(dd_slice_of(row->change, sizeof row->change), iw3_cs("File exists"));
			blocked += 1;
			break;
		}
	}
	iw3_hash_free(&claimed);

	if (blocked > 0)
	{
		snprintf(plan->block_reason, sizeof plan->block_reason,
		         "%zu destination%s cannot be written. Choose another destination or collision policy.", blocked,
		         blocked == 1 ? "" : "s");
	}
	else if (!iw3_block_duplicate_destinations(plan))
	{
		size_t ready = iw3_task_plan_count(plan, IW3_ROW_READY);
		if (plan->rows.count == 0)
		{
			iw3_text_copy(dd_slice_of(plan->block_reason, sizeof plan->block_reason), iw3_cs("Nothing to do."));
		}
		else if (ready == 0)
		{
			iw3_text_copy(dd_slice_of(plan->block_reason, sizeof plan->block_reason),
			              iw3_cs("Every item would be skipped."));
		}
	}
}

dd_string iw3_describe_collisions(const iw3_task_plan* plan, dd_slice_u8 out)
{
	if (out.len == 0)
	{
		return iw3_string_empty();
	}
	out.p[0] = '\0';
	if (plan == NULL || plan->collisions == 0)
	{
		return iw3_string_empty();
	}
	dd_string res = iw3_string_empty();
	char buf[256];
	if (plan->collision_skips > 0)
	{
		int n = snprintf(buf, sizeof buf, "%zu item%s will be skipped because the destination exists.",
		                 plan->collision_skips, plan->collision_skips == 1 ? "" : "s");
		if (n > 0)
		{
			res = iw3_text_append(out, dd_string_make((const uint8_t*)buf, (size_t)n));
		}
	}
	if (plan->renames > 0)
	{
		if (res.len > 0)
		{
			res = iw3_text_append(out, iw3_cs(" "));
		}
		int n = snprintf(buf, sizeof buf, "%zu item%s will be given a new name to avoid a collision.", plan->renames,
		                 plan->renames == 1 ? "" : "s");
		if (n > 0)
		{
			res = iw3_text_append(out, dd_string_make((const uint8_t*)buf, (size_t)n));
		}
	}
	if (plan->replacements > 0)
	{
		if (res.len > 0)
		{
			res = iw3_text_append(out, iw3_cs(" "));
		}
		int n = snprintf(buf, sizeof buf, "%zu existing destination%s will be replaced.", plan->replacements,
		                 plan->replacements == 1 ? "" : "s");
		if (n > 0)
		{
			res = iw3_text_append(out, dd_string_make((const uint8_t*)buf, (size_t)n));
		}
	}
	return res;
}

dd_string iw3_summarize_results(const iw3_task_plan* plan, dd_slice_u8 out)
{
	if (out.len == 0)
	{
		return iw3_string_empty();
	}
	out.p[0] = '\0';
	if (plan == NULL)
	{
		return iw3_string_empty();
	}
	size_t success = iw3_task_plan_count(plan, IW3_ROW_SUCCESS);
	size_t failed = iw3_task_plan_count(plan, IW3_ROW_FAILED);
	size_t skipped = iw3_task_plan_count(plan, IW3_ROW_SKIPPED);
	size_t not_run = iw3_task_plan_count(plan, IW3_ROW_NOT_RUN);

	char buf[256];
	int n = snprintf(buf, sizeof buf, "%zu succeeded", success);
	dd_string res = n > 0 ? iw3_text_copy(out, dd_string_make((const uint8_t*)buf, (size_t)n)) : iw3_string_empty();
	if (failed > 0)
	{
		n = snprintf(buf, sizeof buf, ", %zu failed", failed);
		if (n > 0)
		{
			res = iw3_text_append(out, dd_string_make((const uint8_t*)buf, (size_t)n));
		}
	}
	if (skipped > 0)
	{
		n = snprintf(buf, sizeof buf, ", %zu skipped", skipped);
		if (n > 0)
		{
			res = iw3_text_append(out, dd_string_make((const uint8_t*)buf, (size_t)n));
		}
	}
	if (not_run > 0)
	{
		n = snprintf(buf, sizeof buf, ", %zu not run", not_run);
		if (n > 0)
		{
			res = iw3_text_append(out, dd_string_make((const uint8_t*)buf, (size_t)n));
		}
	}

	bool described_error = false;
	for (size_t i = 0; i < plan->rows.count; ++i)
	{
		const iw3_task_row* r = (const iw3_task_row*)iw3_array_at(&plan->rows, i);
		if (r->state == IW3_ROW_FAILED && r->detail[0] != '\0')
		{
			res = iw3_text_append(out, iw3_cs(" - "));
			res = iw3_text_append(out, iw3_cs(r->detail));
			described_error = true;
			break;
		}
	}
	if (!described_error)
	{
		for (size_t i = 0; i < plan->rows.count; ++i)
		{
			const iw3_task_row* r = (const iw3_task_row*)iw3_array_at(&plan->rows, i);
			if (r->state == IW3_ROW_NOT_RUN && r->detail[0] != '\0')
			{
				res = iw3_text_append(out, iw3_cs(" - "));
				res = iw3_text_append(out, iw3_cs(r->detail));
				break;
			}
		}
	}
	if (plan->completion_error[0] != '\0')
	{
		res = iw3_text_append(out, iw3_cs(" - "));
		res = iw3_text_append(out, iw3_cs(plan->completion_error));
	}
	return res;
}

void iw3_run_plan(iw3_task_plan* plan, const iw3_cancel* cancel, uint32_t cancel_gen,
                  const iw3_task_run_options* options)
{
	if (plan == NULL || options == NULL)
	{
		return;
	}
	iw3_undo_batch* undo_batch = NULL;
	bool undo_protected = false;
	char protection_failure[IW3_LINE_CAP];
	protection_failure[0] = '\0';

	size_t total = iw3_task_plan_count(plan, IW3_ROW_READY);
	if (options->progress != NULL)
	{
		options->progress(options->progress_ctx, 0, total);
	}

	size_t complete = 0;
	for (size_t index = 0; index < plan->rows.count; ++index)
	{
		iw3_task_row* row = (iw3_task_row*)iw3_array_at(&plan->rows, index);
		if (row->state == IW3_ROW_PENDING || row->state == IW3_ROW_RUNNING)
		{
			row->state = IW3_ROW_NOT_RUN;
		}
		if (row->state == IW3_ROW_BLOCKED)
		{
			row->state = IW3_ROW_FAILED;
			if (row->detail[0] == '\0')
			{
				iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail),
				              row->change[0] != '\0' ? iw3_cs(row->change) : iw3_cs("The item was blocked in Review."));
			}
		}
		if (row->state != IW3_ROW_READY)
		{
			continue;
		}
		if (cancel != NULL && iw3_cancelled(cancel, cancel_gen))
		{
			row->state = IW3_ROW_NOT_RUN;
			if (options->row_progress != NULL)
			{
				options->row_progress(options->row_progress_ctx, index, row);
			}
			continue;
		}

		row->state = IW3_ROW_RUNNING;
		if (options->row_progress != NULL)
		{
			options->row_progress(options->row_progress_ctx, index, row);
		}

		if (options->revalidate != NULL && !options->revalidate(options->revalidate_ctx, row))
		{
			row->state = IW3_ROW_FAILED;
			if (row->detail[0] == '\0')
			{
				iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail),
				              iw3_cs("The file changed after it was reviewed."));
			}
		}
		else if (options->act == NULL)
		{
			row->state = IW3_ROW_FAILED;
			iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail),
			              iw3_cs("No operation was supplied for this item."));
		}
		else
		{
			bool protected_row = true;
			if (options->undo_paths != NULL)
			{
				if (undo_batch == NULL)
				{
					iw3_undo_history* h = options->undo_history != NULL ? options->undo_history
					                                                    : iw3_undo_history_instance();
					if (h != NULL)
					{
						undo_batch = iw3_undo_history_begin(h, iw3_cs(options->undo_label));
					}
					if (undo_batch == NULL)
					{
						/* Without a batch the row would change a file Undo cannot restore: it does not run. */
						iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail),
						              h != NULL ? iw3_cs("Undo could not start, so the item was not changed.")
						                        : iw3_cs("Undo history is not initialized."));
						protected_row = false;
					}
				}
				if (undo_batch != NULL)
				{
					iw3_array prot_paths;
					iw3_array_init(&prot_paths, sizeof(dd_string));
					if (options->undo_all_before_run && !undo_protected)
					{
						for (size_t k = 0; k < plan->rows.count; ++k)
						{
							const iw3_task_row* item = (const iw3_task_row*)iw3_array_at(&plan->rows, k);
							if (item->state != IW3_ROW_READY && item->state != IW3_ROW_RUNNING)
							{
								continue;
							}
							options->undo_paths(options->undo_paths_ctx, item, &prot_paths);
						}
					}
					else if (!options->undo_all_before_run)
					{
						options->undo_paths(options->undo_paths_ctx, row, &prot_paths);
					}
					protected_row = protection_failure[0] == '\0' &&
					                iw3_undo_batch_protect(undo_batch,
					                                       (dd_view_string){(const dd_string*)prot_paths.p,
					                                                        prot_paths.count},
					                                       dd_slice_of(row->detail, sizeof row->detail));
					iw3_array_free(&prot_paths);
					if (options->undo_all_before_run)
					{
						undo_protected = true;
						if (!protected_row && protection_failure[0] == '\0')
						{
							iw3_text_copy(dd_slice_of(protection_failure, sizeof protection_failure),
							              iw3_cs(row->detail));
						}
						if (protection_failure[0] != '\0')
						{
							iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail), iw3_cs(protection_failure));
						}
					}
				}
			}

			bool ran = protected_row && (cancel == NULL || !iw3_cancelled(cancel, cancel_gen));
			if (!protected_row)
			{
				row->state = IW3_ROW_FAILED;
			}
			else if (!ran)
			{
				row->state = IW3_ROW_NOT_RUN;
			}
			else
			{
				options->act(options->act_ctx, row);
			}

			if (row->state == IW3_ROW_RUNNING)
			{
				row->state = IW3_ROW_SUCCESS;
			}
			else if (row->state != IW3_ROW_SUCCESS && row->state != IW3_ROW_FAILED && row->state != IW3_ROW_SKIPPED &&
			         row->state != IW3_ROW_NOT_RUN)
			{
				row->state = IW3_ROW_FAILED;
				if (row->detail[0] == '\0')
				{
					iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail),
					              iw3_cs("The operation did not report a completed outcome."));
				}
			}

			if (undo_batch != NULL && ran && (row->state == IW3_ROW_SUCCESS || options->undo_partial))
			{
				iw3_array bundle, mutated;
				iw3_array_init(&bundle, sizeof(dd_string));
				iw3_array_init(&mutated, sizeof(dd_string));
				options->undo_paths(options->undo_paths_ctx, row, &bundle);
				if (options->undo_mutated_paths != NULL)
				{
					options->undo_mutated_paths(options->undo_mutated_paths_ctx, row, &mutated);
				}
				else
				{
					(void)iw3_array_copy(&mutated, &bundle);
				}
				if (mutated.count > 0)
				{
					const iw3_array* comp = row->state == IW3_ROW_SUCCESS ? &bundle : &mutated;
					char err_buf[IW3_LINE_CAP];
					err_buf[0] = '\0';
					if (!iw3_undo_batch_completed_mutated(undo_batch,
					                                      (dd_view_string){(const dd_string*)comp->p, comp->count},
					                                      (dd_view_string){(const dd_string*)mutated.p, mutated.count},
					                                      dd_slice_of(err_buf, sizeof err_buf)))
					{
						iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail), iw3_cs(err_buf));
						iw3_text_copy(dd_slice_of(plan->completion_error, sizeof plan->completion_error),
						              iw3_cs(err_buf));
					}
				}
				iw3_array_free(&bundle);
				iw3_array_free(&mutated);
			}
		}

		complete += 1;
		if (options->row_progress != NULL)
		{
			options->row_progress(options->row_progress_ctx, index, row);
		}
		if (options->progress != NULL)
		{
			options->progress(options->progress_ctx, complete, total);
		}
	}

	if (options->finish != NULL)
	{
		options->finish(options->finish_ctx, plan);
	}
	if (undo_batch != NULL)
	{
		char err_buf[IW3_LINE_CAP];
		err_buf[0] = '\0';
		if (!iw3_undo_batch_finish(undo_batch, dd_slice_of(err_buf, sizeof err_buf)))
		{
			if (plan->completion_error[0] != '\0')
			{
				iw3_text_append(dd_slice_of(plan->completion_error, sizeof plan->completion_error), iw3_cs(" "));
			}
			iw3_text_append(dd_slice_of(plan->completion_error, sizeof plan->completion_error), iw3_cs(err_buf));
		}
		iw3_undo_batch_release(undo_batch);
	}
}

typedef struct iw3_runner_job
{
	iw3_shared shared; /* IW3_SHARED_RUNNER_JOB */
	sys_mutex mutex;
	iw3_task_runner* runner;
	iw3_cancel cancel;
	uint32_t cancel_gen;
	uint64_t generation;
	iw3_task_runner_phase phase;
	iw3_task_analyze_fn analyze_fn;
	void* analyze_ctx;
	iw3_task_plan plan;
	iw3_task_run_options run_options;
} iw3_runner_job;

struct iw3_task_runner
{
	iw3_task_runner_progress_fn on_progress;
	void* on_progress_ctx;
	iw3_task_row_progress_fn on_row_progress;
	void* on_row_progress_ctx;
	iw3_task_runner_plan_fn on_analyzed;
	void* on_analyzed_ctx;
	iw3_task_runner_plan_fn on_finished;
	void* on_finished_ctx;

	iw3_runner_job* job;
	uint64_t generation;
	iw3_task_runner_phase phase;
};

static void runner_job_release(iw3_shared* s)
{
	iw3_runner_job* j = (iw3_runner_job*)s;
	iw3_task_plan_free(&j->plan);
}

static bool runner_accepts(const iw3_task_runner* r, const iw3_runner_job* j)
{
	return r != NULL && j != NULL && r->job == j && j->generation == r->generation;
}

typedef struct runner_progress_post
{
	const iw3_runner_job* job;
	size_t complete;
	size_t total;
} runner_progress_post;

typedef struct runner_row_post
{
	const iw3_runner_job* job;
	size_t index;
	iw3_task_row* row;
} runner_row_post;

typedef struct runner_plan_post
{
	const iw3_runner_job* job;
	iw3_task_plan* plan;
	bool is_analyze;
} runner_plan_post;

static void on_runner_progress_ui(dd_view_u8 payload)
{
	if (payload.len != sizeof(runner_progress_post))
	{
		return;
	}
	runner_progress_post msg;
	memcpy(&msg, payload.p, sizeof msg);
	sys_mutex_lock_shared((sys_mutex*)(uintptr_t)&msg.job->mutex);
	iw3_task_runner* r = msg.job->runner;
	if (runner_accepts(r, msg.job) && r->on_progress != NULL)
	{
		r->on_progress(r->on_progress_ctx, msg.job->phase, msg.complete, msg.total);
	}
	sys_mutex_unlock_shared((sys_mutex*)(uintptr_t)&msg.job->mutex);
	iw3_shared_release(&msg.job->shared);
}

static void on_runner_row_ui(dd_view_u8 payload)
{
	if (payload.len != sizeof(runner_row_post))
	{
		return;
	}
	runner_row_post msg;
	memcpy(&msg, payload.p, sizeof msg);
	sys_mutex_lock_shared((sys_mutex*)(uintptr_t)&msg.job->mutex);
	iw3_task_runner* r = msg.job->runner;
	if (runner_accepts(r, msg.job) && r->on_row_progress != NULL && msg.row != NULL)
	{
		r->on_row_progress(r->on_row_progress_ctx, msg.index, msg.row);
	}
	sys_mutex_unlock_shared((sys_mutex*)(uintptr_t)&msg.job->mutex);
	if (msg.row != NULL)
	{
		iw3_array_free(&msg.row->sidecars);
		if (msg.row->context != NULL)
		{
			iw3_shared_release(msg.row->context);
		}
		dd_free(iw3_alloc_process(), msg.row, sizeof(iw3_task_row));
	}
	iw3_shared_release(&msg.job->shared);
}

static void on_runner_plan_ui(dd_view_u8 payload)
{
	if (payload.len != sizeof(runner_plan_post))
	{
		return;
	}
	runner_plan_post msg;
	memcpy(&msg, payload.p, sizeof msg);
	sys_mutex_lock_exclusive((sys_mutex*)(uintptr_t)&msg.job->mutex);
	iw3_task_runner* r = msg.job->runner;
	if (runner_accepts(r, msg.job) && msg.plan != NULL)
	{
		if (msg.is_analyze)
		{
			if (iw3_cancelled(&msg.job->cancel, msg.job->cancel_gen))
			{
				iw3_text_copy(dd_slice_of(msg.plan->block_reason, sizeof msg.plan->block_reason),
				              iw3_cs("Analysis cancelled. Analyze again before running."));
			}
			else if (msg.plan->block_reason[0] == '\0')
			{
				if (iw3_task_plan_count(msg.plan, IW3_ROW_BLOCKED) > 0)
				{
					iw3_text_copy(dd_slice_of(msg.plan->block_reason, sizeof msg.plan->block_reason),
					              iw3_cs("Resolve the blocked items before running."));
				}
				else if (iw3_task_plan_count(msg.plan, IW3_ROW_READY) == 0)
				{
					iw3_text_copy(dd_slice_of(msg.plan->block_reason, sizeof msg.plan->block_reason),
					              iw3_cs("Nothing to do."));
				}
			}
		}
		iw3_task_runner_plan_fn cb = msg.is_analyze ? r->on_analyzed : r->on_finished;
		void* cb_ctx = msg.is_analyze ? r->on_analyzed_ctx : r->on_finished_ctx;
		iw3_shared_release(&r->job->shared);
		r->job = NULL;
		r->phase = IW3_RUNNER_IDLE;
		sys_mutex_unlock_exclusive((sys_mutex*)(uintptr_t)&msg.job->mutex);
		if (cb != NULL)
		{
			cb(cb_ctx, msg.plan);
		}
	}
	else
	{
		sys_mutex_unlock_exclusive((sys_mutex*)(uintptr_t)&msg.job->mutex);
	}
	if (msg.plan != NULL)
	{
		iw3_task_plan_free(msg.plan);
		dd_free(iw3_alloc_process(), msg.plan, sizeof(iw3_task_plan));
	}
	iw3_shared_release(&msg.job->shared);
}

static void free_runner_row(iw3_task_row* row)
{
	if (row == NULL)
	{
		return;
	}
	iw3_array_free(&row->sidecars);
	if (row->context != NULL)
	{
		iw3_shared_release(row->context);
	}
	dd_free(iw3_alloc_process(), row, sizeof(iw3_task_row));
}

static void free_runner_plan(iw3_task_plan* plan)
{
	if (plan != NULL)
	{
		iw3_task_plan_free(plan);
		dd_free(iw3_alloc_process(), plan, sizeof(iw3_task_plan));
	}
}

/* The discards release what an accepted runner post carried when it is dropped unrun: the job's reference, and the
   row or plan copy. */
static void discard_runner_progress(dd_view_u8 payload)
{
	if (payload.len != sizeof(runner_progress_post))
	{
		return;
	}
	runner_progress_post msg;
	memcpy(&msg, payload.p, sizeof msg);
	iw3_shared_release(&msg.job->shared);
}

static void discard_runner_row(dd_view_u8 payload)
{
	if (payload.len != sizeof(runner_row_post))
	{
		return;
	}
	runner_row_post msg;
	memcpy(&msg, payload.p, sizeof msg);
	free_runner_row(msg.row);
	iw3_shared_release(&msg.job->shared);
}

static void discard_runner_plan(dd_view_u8 payload)
{
	if (payload.len != sizeof(runner_plan_post))
	{
		return;
	}
	runner_plan_post msg;
	memcpy(&msg, payload.p, sizeof msg);
	free_runner_plan(msg.plan);
	iw3_shared_release(&msg.job->shared);
}

static const iw3_disposable_task runner_progress_task = {on_runner_progress_ui, discard_runner_progress};
static const iw3_disposable_task runner_row_task = {on_runner_row_ui, discard_runner_row};
static const iw3_disposable_task runner_plan_task = {on_runner_plan_ui, discard_runner_plan};

static void worker_progress_cb(void* ctx, size_t complete, size_t total)
{
	const iw3_runner_job* j = (const iw3_runner_job*)ctx;
	runner_progress_post msg = {(const iw3_runner_job*)iw3_shared_retain(&j->shared), complete, total};
	if (iw3_ui_post_disposable(&runner_progress_task, IW3_PAYLOAD(msg)) != DD_OK)
	{
		iw3_shared_release(&msg.job->shared);
	}
}

static void worker_row_progress_cb(void* ctx, size_t index, const iw3_task_row* row)
{
	const iw3_runner_job* j = (const iw3_runner_job*)ctx;
	iw3_task_row* copy = (iw3_task_row*)dd_alloc(iw3_alloc_process(), sizeof(iw3_task_row));
	if (copy == NULL)
	{
		return;
	}
	*copy = *row;
	iw3_array_init(&copy->sidecars, sizeof(dd_string));
	(void)iw3_array_copy(&copy->sidecars, &row->sidecars);
	if (copy->context != NULL)
	{
		iw3_shared_retain(copy->context);
	}
	runner_row_post msg = {(const iw3_runner_job*)iw3_shared_retain(&j->shared), index, copy};
	if (iw3_ui_post_disposable(&runner_row_task, IW3_PAYLOAD(msg)) != DD_OK)
	{
		free_runner_row(copy);
		iw3_shared_release(&msg.job->shared);
	}
}

static void analyze_worker_task(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_runner_job*))
	{
		return;
	}
	iw3_runner_job* j = NULL;
	memcpy(&j, payload.p, sizeof j);
	iw3_task_plan* out = (iw3_task_plan*)dd_alloc(iw3_alloc_process(), sizeof(iw3_task_plan));
	if (out != NULL)
	{
		iw3_task_plan_init(out);
		if (!iw3_cancelled(&j->cancel, j->cancel_gen) && j->analyze_fn != NULL)
		{
			j->analyze_fn(j->analyze_ctx, &j->cancel, j->cancel_gen, worker_progress_cb, j, out);
		}
		out->generation = j->generation;
		runner_plan_post msg = {(const iw3_runner_job*)iw3_shared_retain(&j->shared), out, true};
		if (iw3_ui_post_disposable(&runner_plan_task, IW3_PAYLOAD(msg)) != DD_OK)
		{
			free_runner_plan(out);
			iw3_shared_release(&msg.job->shared);
		}
	}
	iw3_shared_release(&j->shared);
}

static void run_worker_task(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_runner_job*))
	{
		return;
	}
	iw3_runner_job* j = NULL;
	memcpy(&j, payload.p, sizeof j);
	iw3_task_run_options opts = j->run_options;
	opts.progress = worker_progress_cb;
	opts.progress_ctx = j;
	opts.row_progress = worker_row_progress_cb;
	opts.row_progress_ctx = j;

	iw3_run_plan(&j->plan, &j->cancel, j->cancel_gen, &opts);

	iw3_task_plan* out = (iw3_task_plan*)dd_alloc(iw3_alloc_process(), sizeof(iw3_task_plan));
	if (out != NULL)
	{
		if (iw3_task_plan_copy(out, &j->plan) == DD_OK)
		{
			runner_plan_post msg = {(const iw3_runner_job*)iw3_shared_retain(&j->shared), out, false};
			if (iw3_ui_post_disposable(&runner_plan_task, IW3_PAYLOAD(msg)) != DD_OK)
			{
				free_runner_plan(out);
				iw3_shared_release(&msg.job->shared);
			}
		}
		else
		{
			dd_free(iw3_alloc_process(), out, sizeof(iw3_task_plan));
		}
	}
	iw3_shared_release(&j->shared);
}

static void discard_runner_job(dd_view_u8 payload)
{
	iw3_runner_job* j = NULL;
	memcpy(&j, payload.p, sizeof j);
	iw3_shared_release(&j->shared);
}

static const iw3_disposable_task runner_analyze_task = {analyze_worker_task, discard_runner_job};
static const iw3_disposable_task runner_run_task = {run_worker_task, discard_runner_job};

iw3_task_runner* iw3_task_runner_create(void)
{
	iw3_task_runner* r = (iw3_task_runner*)dd_alloc(iw3_alloc_process(), sizeof(iw3_task_runner));
	if (r == NULL)
	{
		return NULL;
	}
	memset(r, 0, sizeof *r);
	r->generation = 1;
	r->phase = IW3_RUNNER_IDLE;
	return r;
}

void iw3_task_runner_destroy(iw3_task_runner* runner)
{
	if (runner == NULL)
	{
		return;
	}
	(void)iw3_task_runner_invalidate(runner);
	dd_free(iw3_alloc_process(), runner, sizeof(iw3_task_runner));
}

void iw3_task_runner_set_callbacks(iw3_task_runner* runner, iw3_task_runner_progress_fn on_progress,
                                   void* on_progress_ctx, iw3_task_row_progress_fn on_row_progress,
                                   void* on_row_progress_ctx, iw3_task_runner_plan_fn on_analyzed,
                                   void* on_analyzed_ctx, iw3_task_runner_plan_fn on_finished, void* on_finished_ctx)
{
	if (runner == NULL)
	{
		return;
	}
	runner->on_progress = on_progress;
	runner->on_progress_ctx = on_progress_ctx;
	runner->on_row_progress = on_row_progress;
	runner->on_row_progress_ctx = on_row_progress_ctx;
	runner->on_analyzed = on_analyzed;
	runner->on_analyzed_ctx = on_analyzed_ctx;
	runner->on_finished = on_finished;
	runner->on_finished_ctx = on_finished_ctx;
}

uint64_t iw3_task_runner_invalidate(iw3_task_runner* runner)
{
	if (runner == NULL)
	{
		return 0;
	}
	if (runner->job != NULL)
	{
		sys_mutex_lock_exclusive(&runner->job->mutex);
		(void)iw3_cancel_begin(&runner->job->cancel);
		runner->job->runner = NULL;
		sys_mutex_unlock_exclusive(&runner->job->mutex);
		iw3_shared_release(&runner->job->shared);
		runner->job = NULL;
	}
	runner->phase = IW3_RUNNER_IDLE;
	runner->generation += 1;
	return runner->generation;
}

bool iw3_task_runner_analyze(iw3_task_runner* runner, iw3_task_analyze_fn work, void* work_ctx)
{
	if (runner == NULL || work == NULL || iw3_task_runner_busy(runner))
	{
		return false;
	}
	(void)iw3_task_runner_invalidate(runner);

	iw3_runner_job* j = (iw3_runner_job*)iw3_shared_alloc(sizeof(iw3_runner_job), IW3_SHARED_RUNNER_JOB,
	                                                      runner_job_release);
	if (j == NULL)
	{
		return false;
	}
	j->runner = runner;
	j->generation = runner->generation;
	j->phase = IW3_RUNNER_ANALYZING;
	j->cancel_gen = iw3_cancel_begin(&j->cancel);
	j->analyze_fn = work;
	j->analyze_ctx = work_ctx;
	iw3_task_plan_init(&j->plan);

	runner->job = j;
	runner->phase = IW3_RUNNER_ANALYZING;

	iw3_runner_job* arg = (iw3_runner_job*)(uintptr_t)iw3_shared_retain(&j->shared);
	if (iw3_async_post_disposable(IW3_QUEUE_TASK, &runner_analyze_task, IW3_PAYLOAD(arg)) != DD_OK)
	{
		iw3_shared_release(&arg->shared);
		(void)iw3_task_runner_invalidate(runner);
		return false;
	}
	return true;
}

bool iw3_task_runner_run(iw3_task_runner* runner, const iw3_task_plan* plan, const iw3_task_run_options* options)
{
	if (runner == NULL || plan == NULL || options == NULL || iw3_task_runner_busy(runner) ||
	    !iw3_task_plan_can_run(plan) || iw3_task_plan_count(plan, IW3_ROW_READY) == 0 ||
	    plan->generation != runner->generation)
	{
		return false;
	}

	iw3_runner_job* j = (iw3_runner_job*)iw3_shared_alloc(sizeof(iw3_runner_job), IW3_SHARED_RUNNER_JOB,
	                                                      runner_job_release);
	if (j == NULL)
	{
		return false;
	}
	if (iw3_task_plan_copy(&j->plan, plan) != DD_OK)
	{
		iw3_shared_release(&j->shared);
		return false;
	}
	j->runner = runner;
	j->generation = plan->generation;
	j->phase = IW3_RUNNER_RUNNING;
	j->cancel_gen = iw3_cancel_begin(&j->cancel);
	j->run_options = *options;

	runner->job = j;
	runner->phase = IW3_RUNNER_RUNNING;

	iw3_runner_job* arg = (iw3_runner_job*)(uintptr_t)iw3_shared_retain(&j->shared);
	if (iw3_async_post_disposable(IW3_QUEUE_TASK, &runner_run_task, IW3_PAYLOAD(arg)) != DD_OK)
	{
		iw3_shared_release(&arg->shared);
		(void)iw3_task_runner_invalidate(runner);
		return false;
	}
	return true;
}

void iw3_task_runner_cancel(iw3_task_runner* runner)
{
	if (runner != NULL && runner->job != NULL)
	{
		(void)iw3_cancel_begin(&runner->job->cancel);
	}
}

iw3_task_runner_phase iw3_task_runner_phase_now(const iw3_task_runner* runner)
{
	return runner != NULL ? runner->phase : IW3_RUNNER_IDLE;
}

bool iw3_task_runner_busy(const iw3_task_runner* runner)
{
	return runner != NULL && runner->phase != IW3_RUNNER_IDLE;
}

uint64_t iw3_task_runner_generation(const iw3_task_runner* runner)
{
	return runner != NULL ? runner->generation : 0;
}
