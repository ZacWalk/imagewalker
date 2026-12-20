// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Takes the window's own pixels, which libdesktop captures on every system, as a PNG: the timed screenshot
// --screenshot saves (Screenshot.cpp).

#include "app_screenshot.h"

#include "app_diagnostics.h"
#include "libdesktop/platform/window.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/path.h"
#include "libfiles/encode.h"

#include <stdio.h>

typedef struct iw3_screenshot_state
{
	iw3_screenshot_request request;
	uint64_t window_key;
	bool attempted;
	bool saved;
	bool active;
} iw3_screenshot_state;

static iw3_screenshot_state g_screenshot;

static void report_with_path(dd_string text, dd_string output)
{
	char buf[IW3_PATH_CAP + 256];
	int n = 0;
	if (output.len > 0)
	{
		n = snprintf(buf, sizeof buf, "ImageWalker screenshot: %.*s %.*s", (int)text.len, (const char*)text.p,
		             (int)output.len, (const char*)output.p);
	}
	else
	{
		n = snprintf(buf, sizeof buf, "ImageWalker screenshot: %.*s", (int)text.len, (const char*)text.p);
	}
	if (n > 0)
	{
		const size_t len = (size_t)n < sizeof buf ? (size_t)n : sizeof buf - 1u;
		iw3_diagnostics_write((dd_string){(const uint8_t*)buf, len});
	}
}

static bool save_window_png(uint64_t window_key, dd_string output)
{
	pf_window_info info;
	if (pf_window_get(window_key, &info) != DD_OK)
	{
		return false;
	}
	if (info.size.width <= 0 || info.size.height <= 0)
	{
		return false;
	}
	if ((uint64_t)info.size.width * (uint64_t)info.size.height > UINT64_C(40000000))
	{
		return false;
	}

	iw3_image* img = iw3_image_create(DD_PIXEL_BGRA8, info.size.width, info.size.height);
	if (img == NULL)
	{
		return false;
	}

	if (pf_window_screenshot(window_key, img->pixels) != DD_OK)
	{
		iw3_image_release(img);
		return false;
	}

	/* A window is opaque: its picture is kept as colour alone, with no alpha channel. */
	dd_image_view view = iw3_image_view(img);
	view.format = DD_PIXEL_BGRX8;

	char temp_buf[IW3_PATH_CAP];
	dd_string temp_path = iw3_string_empty();
	sys_file file = {0};
	dd_error err = {0};
	dd_status st = sys_temp_file_beside(output, iw3_cs(".tmp"), dd_slice_of(temp_buf, sizeof temp_buf), &temp_path,
	                                    &file, &err);
	if (st != DD_OK)
	{
		iw3_image_release(img);
		return false;
	}

	dd_arena scratch = {0};
	dd_arena_init_growable(&scratch, iw3_alloc(), 16384u);
	const dd_file_writer writer = sys_file_writer(&file);
	st = lf_encode_png(&view, NULL, iw3_alloc(), &scratch, &writer, NULL, &err);
	dd_arena_free(&scratch);
	iw3_image_release(img);

	if (st == DD_OK)
	{
		st = sys_file_flush(&file, &err);
	}
	sys_file_close(&file);

	if (st != DD_OK)
	{
		(void)sys_path_delete(temp_path, NULL);
		iw3_log(iw3_cs("screenshot"), iw3_text_of((dd_view_u8){(const uint8_t*)err.text, sizeof err.text}));
		return false;
	}

	/* no_replace: sys_path_rename fails with DD_EXISTS if output already exists. */
	st = sys_path_rename(temp_path, output, &err);
	if (st != DD_OK)
	{
		(void)sys_path_delete(temp_path, NULL);
		iw3_log(iw3_cs("screenshot"), iw3_text_of((dd_view_u8){(const uint8_t*)err.text, sizeof err.text}));
		return false;
	}
	return true;
}

void iw3_screenshot_take(void)
{
	if (!g_screenshot.active || !pf_window_exists(g_screenshot.window_key))
	{
		return;
	}

	g_screenshot.active = false;
	g_screenshot.attempted = true;
	const dd_string out = iw3_text_of(
		(dd_view_u8){(const uint8_t*)g_screenshot.request.output, sizeof g_screenshot.request.output});
	g_screenshot.saved = save_window_png(g_screenshot.window_key, out);
	report_with_path(g_screenshot.saved ? iw3_cs("saved:") : iw3_cs("could not capture or write a new PNG:"), out);
	(void)pf_window_close(g_screenshot.window_key);
}

iw3_screenshot_request iw3_screenshot_parse_args(dd_view_string args)
{
	iw3_screenshot_request req;
	memset(&req, 0, sizeof req);

	if (args.len < 2u || !dd_string_eq(args.p[1], iw3_cs("--screenshot")))
	{
		return req;
	}

	req.enabled = true;
	if ((args.len != 3u && args.len != 4u) || args.p[2].len == 0)
	{
		return req;
	}

	const dd_string ext = sys_path_extension(args.p[2]);
	if (!iw3_text_ieq(ext, iw3_cs(".png")))
	{
		return req;
	}

	if (args.len == 4u)
	{
		if (args.p[3].len == 0)
		{
			return req;
		}
		sys_file_info info;
		if (sys_path_info(args.p[3], &info, NULL) != DD_OK ||
		    (info.kind != SYS_KIND_DIRECTORY && info.kind != SYS_KIND_FILE))
		{
			return req;
		}
		(void)iw3_text_copy(dd_slice_of(req.input, sizeof req.input), args.p[3]);
	}

	(void)iw3_text_copy(dd_slice_of(req.output, sizeof req.output), args.p[2]);
	return req;
}

void iw3_screenshot_report(dd_string text)
{
	report_with_path(text, iw3_string_empty());
}

void iw3_screenshot_report_usage(void)
{
	report_with_path(iw3_cs("usage: --screenshot <new PNG file> [existing folder or image]"), iw3_string_empty());
}

bool iw3_screenshot_arm(const iw3_screenshot_request* request, uint64_t window_key)
{
	LD_CHECK(request != NULL);
	if (!request->enabled)
	{
		return true;
	}
	if (window_key == 0 || !pf_window_exists(window_key))
	{
		return false;
	}

	g_screenshot.request = *request;
	g_screenshot.window_key = window_key;
	g_screenshot.attempted = false;
	g_screenshot.saved = false;
	g_screenshot.active = true;
	return true;
}

int iw3_screenshot_result(int code)
{
	if (!g_screenshot.request.enabled || code != 0 || g_screenshot.saved)
	{
		return code;
	}
	if (!g_screenshot.attempted)
	{
		iw3_screenshot_report(iw3_cs("the window closed before a screenshot was saved."));
	}
	return 1;
}
