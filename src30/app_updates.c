// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Implements ImageWalker 3.0's version check against imagewalker.com (Updates.cpp).

#include "app_updates.h"

#include "iw3_async.h"
#include "ui_dialog.h"
#include "libdesktop/platform/app.h"
#include "libdesktop/sys/atomic.h"
#include "libdesktop/sys/sync.h"
#include "libdesktop/sys/thread.h"
#include "libdesktop/text/json.h"
#include "libdesktop/ui/window.h"

#include <stdio.h>

dd_string iw3_updates_setup_file_name(sys_machine_arch machine)
{
	if (machine == SYS_ARCH_X86)
	{
		return iw3_cs("imagewalker-3.0-setup-x86.exe");
	}
	return iw3_cs("imagewalker-3.0-setup.exe");
}

bool iw3_updates_is_newer(dd_string available, dd_string current)
{
	iw3_app_version offered;
	iw3_app_version installed;
	if (!iw3_app_version_parse(available, &offered) || !iw3_app_version_parse(current, &installed))
	{
		return false;
	}
	return iw3_app_version_compare(offered, installed) > 0;
}

dd_string iw3_updates_build_path(dd_string version, dd_string os_name, bool has_first_run, bool first_run_ever,
                                 bool has_packed_env, uint64_t packed_env, dd_slice_u8 out)
{
	char buf[512];
	int pos = snprintf(buf, sizeof buf, "/ver?v=%.*s", (int)version.len, (const char*)version.p);
	if (pos <= 0 || (size_t)pos >= sizeof buf)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}

	size_t used = (size_t)pos;
	if (has_first_run)
	{
		const int n = snprintf(buf + used, sizeof buf - used, "&f=%s", first_run_ever ? "1" : "0");
		if (n > 0 && (size_t)n < sizeof buf - used)
		{
			used += (size_t)n;
		}
	}
	if (os_name.len > 0)
	{
		const int n = snprintf(buf + used, sizeof buf - used, "&os=%.*s", (int)os_name.len, (const char*)os_name.p);
		if (n > 0 && (size_t)n < sizeof buf - used)
		{
			used += (size_t)n;
		}
	}
	if (has_packed_env)
	{
		const int n = snprintf(buf + used, sizeof buf - used, "&s=%" PRIx64, packed_env);
		if (n > 0 && (size_t)n < sizeof buf - used)
		{
			used += (size_t)n;
		}
	}

	return iw3_text_copy(out, (dd_string){(const uint8_t*)buf, used});
}

iw3_update_check_result iw3_updates_parse_response(int32_t status_code, dd_string body, dd_string current_version)
{
	iw3_update_check_result result;
	memset(&result, 0, sizeof result);

	if (status_code != 200 || body.len == 0)
	{
		return result;
	}

	dd_arena scratch = {0};
	dd_arena_init_growable(&scratch, iw3_alloc(), 8192u);
	dd_pack pack = {0};
	pack.alloc = iw3_alloc();
	const txt_json* doc = NULL;

	if (txt_json_parse(body, &scratch, &pack, &doc, NULL) != DD_OK || doc == NULL)
	{
		dd_arena_free(&scratch);
		return result;
	}

	const txt_json_node root = txt_json_root(doc);
	if (txt_json_kind_of(doc, root) == TXT_JSON_OBJECT)
	{
		const txt_json_node ver_node = txt_json_find(doc, root, iw3_cs("current_version"));
		if (ver_node != TXT_JSON_NONE && txt_json_kind_of(doc, ver_node) == TXT_JSON_STRING)
		{
			const dd_string ver = txt_json_string(doc, ver_node);
			iw3_app_version parsed;
			if (ver.len < sizeof result.current_version && iw3_app_version_parse(ver, &parsed))
			{
				result.ok = true;
				(void)iw3_text_copy(dd_slice_of(result.current_version, sizeof result.current_version), ver);
				result.update_available = iw3_updates_is_newer(ver, current_version);
			}
		}
	}

	if (pack.allocated)
	{
		dd_block_free(&doc->block, iw3_alloc());
	}
	dd_arena_free(&scratch);
	return result;
}

iw3_update_check_result iw3_updates_check_online(dd_string current_version, bool has_first_run, bool first_run_ever,
                                                 bool include_environment)
{
	iw3_update_check_result empty;
	memset(&empty, 0, sizeof empty);

	const sys_environment_facts facts = sys_environment_facts_now();
	const uint64_t packed = include_environment ? sys_environment_pack(&facts) : 0;

	char path_buf[512];
	const dd_string path = iw3_updates_build_path(current_version, sys_os_name(), has_first_run, first_run_ever,
	                                              include_environment, packed, dd_slice_of(path_buf, sizeof path_buf));

	web_host_config host_cfg;
	memset(&host_cfg, 0, sizeof host_cfg);
	host_cfg.name = IW3_UPDATES_HOST;

	web_host* host = NULL;
	if (web_host_create(&host_cfg, iw3_alloc(), &host, NULL) != DD_OK || host == NULL)
	{
		return empty;
	}

	web_request req;
	memset(&req, 0, sizeof req);
	req.verb = WEB_GET;
	req.path = path;
	req.max_response_bytes = 65536;

	dd_arena scratch = {0};
	dd_arena_init_growable(&scratch, iw3_alloc(), 16384u);
	dd_pack pack = {0};
	pack.alloc = iw3_alloc();
	const web_response* resp = NULL;

	iw3_update_check_result result = empty;
	if (web_send(host, &req, &scratch, &pack, &resp, NULL) == DD_OK && resp != NULL)
	{
		const dd_view_u8 body = web_response_body(resp);
		result = iw3_updates_parse_response(resp->status, (dd_string){body.p, body.len}, current_version);
		if (pack.allocated)
		{
			dd_block_free(&resp->block, iw3_alloc());
		}
	}

	dd_arena_free(&scratch);
	web_host_destroy(host, iw3_alloc());
	return result;
}

bool iw3_updates_can_install(void)
{
	return sys_environment_facts_now().family == SYS_FAMILY_WINDOWS;
}

dd_string iw3_updates_tooltip(dd_string available_version, dd_string current_version, dd_slice_u8 out)
{
	char buf[512];
	const int n = snprintf(buf, sizeof buf,
	                       "Update available\nVersion %.*s of ImageWalker is available.\n"
	                       "You are currently using version %.*s.",
	                       (int)available_version.len, (const char*)available_version.p, (int)current_version.len,
	                       (const char*)current_version.p);
	if (n <= 0)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	const size_t len = (size_t)n < sizeof buf ? (size_t)n : sizeof buf - 1u;
	return iw3_text_copy(out, (dd_string){(const uint8_t*)buf, len});
}

/* The busy dialog's state, shared by the caller and the task. Each holds a reference and the last to let go frees it,
   so a task that starts late or runs long never writes to a block that has gone. */
enum
{
	BUSY_QUEUED = 0,
	BUSY_STARTED = 1,
	BUSY_ABANDONED = 2,
	BUSY_FINISHED = 3
};

typedef struct iw3_busy_dialog_ctx
{
	void (*work)(void* ctx);
	void* ctx;
	uint32_t refs;
	uint32_t state;
	uint32_t cancelled;
	sys_event done;
} iw3_busy_dialog_ctx;

static void busy_dialog_release(iw3_busy_dialog_ctx* b)
{
	if (sys_atomic_add_u32(&b->refs, UINT32_MAX) == 1u)
	{
		sys_event_destroy(&b->done);
		dd_free(iw3_alloc(), b, sizeof *b);
	}
}

static void busy_dialog_work_task(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_busy_dialog_ctx*))
	{
		return;
	}
	iw3_busy_dialog_ctx* b = NULL;
	memcpy(&b, payload.p, sizeof b);
	if (b == NULL)
	{
		return;
	}
	/* A caller that gave up before the task started has returned, and its ctx may be gone: the work is skipped. */
	uint32_t expected = BUSY_QUEUED;
	if (sys_atomic_compare_exchange_u32(&b->state, &expected, BUSY_STARTED))
	{
		b->work(b->ctx);
		sys_atomic_store_u32(&b->state, BUSY_FINISHED);
		sys_event_set(&b->done);
	}
	busy_dialog_release(b);
}

static void busy_dialog_discard(dd_view_u8 payload)
{
	iw3_busy_dialog_ctx* b = NULL;
	memcpy(&b, payload.p, sizeof b);
	uint32_t expected = BUSY_QUEUED;
	(void)sys_atomic_compare_exchange_u32(&b->state, &expected, BUSY_ABANDONED);
	sys_event_set(&b->done);
	busy_dialog_release(b);
}

static const iw3_disposable_task busy_dialog_task = {busy_dialog_work_task, busy_dialog_discard};

static void busy_dialog_on_cancel(void* ctx, uint32_t button)
{
	(void)button;
	iw3_busy_dialog_ctx* b = (iw3_busy_dialog_ctx*)ctx;
	if (b != NULL)
	{
		sys_atomic_store_u32(&b->cancelled, 1u);
	}
}

static iw3_updates_busy_test_host* s_busy_test_host;

void iw3_updates_set_busy_test_host(iw3_updates_busy_test_host* host)
{
	s_busy_test_host = host;
}

bool iw3_updates_run_busy_dialog(struct ui_window* window, uint32_t icon, dd_string title, dd_string body,
                                 void (*work)(void* ctx), void* ctx)
{
	const bool test_host = s_busy_test_host != NULL && s_busy_test_host->active;
	if (window == NULL || work == NULL || (!test_host && (ui_window_key(window) == 0 || !pf_is_running())))
	{
		return false;
	}

	iw3_busy_dialog_ctx* b = (iw3_busy_dialog_ctx*)dd_alloc(iw3_alloc(), sizeof *b);
	if (b == NULL)
	{
		return false;
	}
	memset(b, 0, sizeof *b);
	b->work = work;
	b->ctx = ctx;
	b->refs = 1u;
	if (sys_event_init(&b->done, true, false, NULL) != DD_OK)
	{
		dd_free(iw3_alloc(), b, sizeof *b);
		return false;
	}

	if (test_host)
	{
		s_busy_test_host->opened = true;
		if (s_busy_test_host->cancel_immediately)
		{
			s_busy_test_host->cancelled = true;
			sys_atomic_store_u32(&b->cancelled, 1u);
		}
	}
	else
	{
		const dd_string text = body.len > 0 ? body : title;
		if (iw3_dialog_status_show(icon, text, true, busy_dialog_on_cancel, b) != DD_OK)
		{
			busy_dialog_release(b);
			return false;
		}
	}

	/* The task's reference is taken before the post, as an inline task runs and lets go of it within the post. */
	b->refs = 2u;
	if (iw3_async_post_disposable(IW3_QUEUE_WEB, &busy_dialog_task, IW3_PAYLOAD(b)) != DD_OK)
	{
		if (!test_host)
		{
			iw3_dialog_status_close();
		}
		/* The task never ran, so both references are the caller's. */
		busy_dialog_release(b);
		busy_dialog_release(b);
		return false;
	}

	if (test_host)
	{
		if (sys_atomic_load_u32(&b->cancelled) == 0)
		{
			(void)sys_event_wait(&b->done, 5000);
		}
		s_busy_test_host->closed = true;
	}
	else
	{
		while (sys_atomic_load_u32(&b->state) < BUSY_ABANDONED && sys_atomic_load_u32(&b->cancelled) == 0 &&
		       pf_is_running())
		{
			(void)pf_pump(10);
		}
		iw3_dialog_status_close();
	}

	/* A task that has not started never will, and the caller can go. One that has is using ctx, so the caller waits for
	   it, pumping the loop while it runs. */
	uint32_t expected = BUSY_QUEUED;
	(void)sys_atomic_compare_exchange_u32(&b->state, &expected, BUSY_ABANDONED);
	while (sys_atomic_load_u32(&b->state) == BUSY_STARTED)
	{
		if (!test_host && pf_is_running())
		{
			(void)pf_pump(10);
		}
		else
		{
			(void)sys_event_wait(&b->done, SYS_WAIT_INFINITE);
		}
	}
	const bool ok = sys_atomic_load_u32(&b->state) == BUSY_FINISHED && sys_atomic_load_u32(&b->cancelled) == 0;
	busy_dialog_release(b);
	return ok;
}
