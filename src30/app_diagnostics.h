// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: ImageWalker's diagnostics: lines in libdesktop's log of the run, which it keeps beside the executable with
// the last run's as .previous.log, and on an attached console.

#ifndef IW3_APP_DIAGNOSTICS_H
#define IW3_APP_DIAGNOSTICS_H

#include "iw3_base.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* Writes text to the run's log, a line of the log for each of its lines, and to an attached console: stdout, or
   stderr while an agent session keeps stdout for its protocol. Any thread. */
void iw3_diagnostics_write(dd_string text);

/* Directs console output to stderr when stderr_only is true, or stdout when false. Any thread. */
void iw3_diagnostics_console_to_stderr(bool stderr_only);

#ifdef __cplusplus
}
#endif

#endif
