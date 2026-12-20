// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Checks imagewalker.com for newer ImageWalker 3.0 releases: version comparison, /ver request construction,
// response parsing, and whether this system supports running the downloaded Windows setup.

#ifndef IW3_APP_UPDATES_H
#define IW3_APP_UPDATES_H

#include "app_version.h"
#include "iw3_base.h"
#include "libdesktop/sys/info.h"
#include "libdesktop/web/client.h"

#ifdef __cplusplus
extern "C"
{
#endif

static const dd_string IW3_UPDATES_HOST = DD_STR("imagewalker.com");
static const dd_string IW3_UPDATES_DOWNLOADS_URL = DD_STR("https://imagewalker.com/#downloads");
static const dd_string IW3_UPDATES_EXPECTED_SIGNER = DD_STR("Zachariah Walker");

/* The setup an update fetches from imagewalker.com: the 32-bit build's on 32-bit Windows, the 64-bit build's on any
   other. */
dd_string iw3_updates_setup_file_name(sys_machine_arch machine);

typedef struct iw3_update_check_result
{
	bool ok;
	bool update_available;
	char current_version[64];
} iw3_update_check_result;

/* Whether available is strictly newer than current. */
bool iw3_updates_is_newer(dd_string available, dd_string current);

/* Builds the GET /ver query string into out ("/ver?v=...&f=...&os=...&s=..."). Returns a view into out. */
dd_string iw3_updates_build_path(dd_string version, dd_string os_name, bool has_first_run, bool first_run_ever,
                                 bool has_packed_env, uint64_t packed_env, dd_slice_u8 out);

/* Interprets the /ver HTTP response body without touching the network. */
iw3_update_check_result iw3_updates_parse_response(int32_t status_code, dd_string body, dd_string current_version);

/* Queries imagewalker.com/ver synchronously; call from a background worker, never the UI thread. */
iw3_update_check_result iw3_updates_check_online(dd_string current_version, bool has_first_run, bool first_run_ever,
                                                 bool include_environment);

/* True where ImageWalker ships a signed interactive setup that can be launched. */
bool iw3_updates_can_install(void);

/* Tooltip shown when pointing at the title bar's new-version lightbulb button. */
dd_string iw3_updates_tooltip(dd_string available_version, dd_string current_version, dd_slice_u8 out);

struct ui_window;
/* Shows a modal status dialog with Cancel and runs work(ctx) on the web queue, pumping the loop until the work ends or
   the user cancels. True when the work finished uncancelled. Work not yet started when the user cancels never runs;
   work already running keeps ctx, so the call returns only once it has finished. The UI thread. */
bool iw3_updates_run_busy_dialog(struct ui_window* window, uint32_t icon, dd_string title, dd_string body,
                                 void (*work)(void* ctx), void* ctx);

typedef struct iw3_updates_busy_test_host
{
	bool active;
	bool cancel_immediately;
	bool opened;
	bool closed;
	bool cancelled;
} iw3_updates_busy_test_host;

void iw3_updates_set_busy_test_host(iw3_updates_busy_test_host* host);

#ifdef __cplusplus
}
#endif

#endif
