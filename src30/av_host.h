// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: The two things a media session asks of the application that hosts it - repaint, and run
// this on the UI thread. Kept apart from av_player.h so the application's strategies can implement
// it without compiling the player.

#ifndef IW3_AV_HOST_H
#define IW3_AV_HOST_H

#include "iw3_async.h"
#include "iw3_base.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* Non-virtual handle for the two callbacks a media session asks of its host.
   invalidate_view may be called from any thread (or UI thread as the host allows);
   queue_ui posts task's run(payload) to the UI thread, or its discard when the accepted post is dropped. */
typedef struct iw3_av_host
{
	void (*invalidate_view)(void* ctx, uint32_t invalid);
	dd_status (*queue_ui)(void* ctx, const iw3_disposable_task* task, dd_view_u8 payload);
	void* ctx;
} iw3_av_host;

static inline void iw3_av_host_invalidate_view(const iw3_av_host* host, uint32_t invalid)
{
	if (host != NULL && host->invalidate_view != NULL)
	{
		host->invalidate_view(host->ctx, invalid);
	}
}

static inline dd_status iw3_av_host_queue_ui(const iw3_av_host* host, const iw3_disposable_task* task,
                                             dd_view_u8 payload)
{
	if (host != NULL && host->queue_ui != NULL)
	{
		return host->queue_ui(host->ctx, task, payload);
	}
	return iw3_ui_post_disposable(task, payload);
}

void iw3_av_host_set_unavailable(bool unavailable);
bool iw3_av_host_available(void);

#ifdef __cplusplus
}
#endif

#endif
