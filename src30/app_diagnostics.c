// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Writes ImageWalker's diagnostics to libdesktop's log of the run and to an attached console
// (DiagnosticLog.cpp).

#include "app_diagnostics.h"

#include "libdesktop/sys/atomic.h"
#include "libdesktop/sys/console.h"

static uint32_t g_console_to_stderr; /* atomic bool */

void iw3_diagnostics_console_to_stderr(bool stderr_only)
{
	sys_atomic_store_u32(&g_console_to_stderr, stderr_only ? 1u : 0u);
}

void iw3_diagnostics_write(dd_string text)
{
	while (text.len > 0 && (text.p[text.len - 1u] == '\n' || text.p[text.len - 1u] == '\r'))
	{
		text.len -= 1u;
	}

	size_t start = 0;
	for (;;)
	{
		size_t end = start;
		while (end < text.len && text.p[end] != '\n')
		{
			end += 1u;
		}
		size_t line_len = end - start;
		if (line_len > 0 && text.p[start + line_len - 1u] == '\r')
		{
			line_len -= 1u;
		}
		const dd_string line = {text.p + start, line_len};
		iw3_log(iw3_cs("imagewalker"), line);
		if (end >= text.len)
		{
			break;
		}
		start = end + 1u;
	}

	const sys_stream stream = sys_atomic_load_u32(&g_console_to_stderr) != 0 ? SYS_STREAM_ERR : SYS_STREAM_OUT;
	if (text.len > 0)
	{
		/* Console output failure is non-fatal when no console is attached. */
		(void)sys_console_write_text(stream, text, NULL);
	}
	(void)sys_console_write_text(stream, iw3_cs("\n"), NULL);
}
