// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: The timed screenshot --screenshot takes: the window's own pixels, which libdesktop captures on every
// system, saved as a PNG.

#ifndef IW3_APP_SCREENSHOT_H
#define IW3_APP_SCREENSHOT_H

#include "iw3_base.h"

#ifdef __cplusplus
extern "C"
{
#endif

typedef struct iw3_screenshot_request
{
	bool enabled;
	char output[IW3_PATH_CAP];
	char input[IW3_PATH_CAP];
} iw3_screenshot_request;

/* What the command line asks for - --screenshot <new PNG file> [existing folder or image] - enabled without an
   output when its arguments are wrong. */
iw3_screenshot_request iw3_screenshot_parse_args(dd_view_string args);
void iw3_screenshot_report(dd_string text);
void iw3_screenshot_report_usage(void);

/* Names window_key's window as the one --screenshot saves: false when it is not open. app.c's timer, ten seconds after
   the window opens, calls iw3_screenshot_take. UI thread. */
bool iw3_screenshot_arm(const iw3_screenshot_request* request, uint64_t window_key);

/* Saves the armed window as a new PNG, reports where, and closes the window; once only. UI thread. */
void iw3_screenshot_take(void);

/* The process's exit code: a failure when a screenshot was asked for and not saved. */
int iw3_screenshot_result(int code);

#ifdef __cplusplus
}
#endif

#endif
