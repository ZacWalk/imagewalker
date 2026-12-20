// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: What ImageWalker 3.0 tells a crash report of its run, where its reports go, and the raw deflate
// compressor its zip is made with (over libdesktop's sys/crash.h and web/crash.h).

#ifndef IW3_APP_CRASH_REPORT_H
#define IW3_APP_CRASH_REPORT_H

#include "iw3_base.h"
#include "libdesktop/web/crash.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* Where ImageWalker's crash reports go ("diffractor.com", product "ImageWalker"), and how its zip is compressed. */
web_crash_destination iw3_crash_report_destination(void);

/* Formats what the run tells a crash report of itself into out and returns a view of it. */
dd_string iw3_crash_report_text(bool reports, dd_slice_u8 out);

/* Writes iw3_crash_report_text into sys_crash_set_text. */
void iw3_keep_crash_report_text(bool reports);

/* Compresses data as raw deflate (RFC 1951) into arena; answers true with *out set, or false on failure. */
bool iw3_deflate_raw(void* ctx, dd_view_u8 data, dd_arena* arena, dd_view_u8* out);

/* Startup hand-off: holds reports and policy until iw3_send_collected_crash_reports runs on a worker.
   Takes ownership of *reports and zeroes *reports. */
void iw3_collect_crash_reports(web_crash_reports* reports, const web_crash_policy* policy);

/* Sends collected crash reports (once) and frees them. Returns how many were sent. */
size_t iw3_send_collected_crash_reports(void);

#ifdef __cplusplus
}
#endif

#endif
