// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: The self-test runner the test program (test_main.c) gives iw3_app_config, which runs it in place of the
// window: every case, those /test:<filter> names, or all but the clipboard's with /test-no-clipboard.
// The suite and reporting carry forward Tests.cpp.

#ifndef IW3_TEST_RUNNER_H
#define IW3_TEST_RUNNER_H

#include "dd.h"

#include <stdbool.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* Runs the full ImageWalker 3.0 self-test suite in an isolated run folder, optionally skipping the clipboard test, or
   only the cases whose names filter matches (wildcards * and ?; empty: all). Returns the total number of failed checks
   (0 on pass). */
int iw3_test_run(bool skip_clipboard, dd_string filter);

/* Runs one allowlisted case without opening the platform, app, settings or file-based suite fixtures. */
int iw3_test_run_isolated(const char* name);

#ifdef __cplusplus
}
#endif

#endif
