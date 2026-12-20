// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: ImageWalker 3.0's part in its crash reports, over libdesktop's sys/crash.h and web/crash.h.
// The report destination, run text and raw deflate compressor come from CrashReports.cpp.

#include "app_crash_report.h"

#include "app_version.h"
#include "libdesktop/sys/crash.h"
#include "libdesktop/sys/info.h"
#include "libdesktop/sys/sync.h"
#include "libdesktop/web/client.h"

#include <stdio.h>
#include <zlib.h>

static sys_mutex g_collected_mutex;
static web_crash_reports g_collected_reports;
static web_crash_policy g_collected_policy;

static uint32_t crc32c_bytes(dd_view_u8 data)
{
	uint32_t crc = UINT32_C(0xFFFFFFFF);
	for (size_t i = 0; i < data.len; i++)
	{
		crc ^= data.p[i];
		for (int b = 0; b < 8; b++)
		{
			const uint32_t mask = (crc & 1u) != 0 ? UINT32_C(0x82F63B78) : 0u;
			crc = (crc >> 1) ^ mask;
		}
	}
	return crc ^ UINT32_C(0xFFFFFFFF);
}

bool iw3_deflate_raw(void* ctx, dd_view_u8 data, dd_arena* arena, dd_view_u8* out)
{
	(void)ctx;
	LD_CHECK(arena != NULL);
	LD_CHECK(out != NULL);

	if (data.len > UINT32_MAX)
	{
		return false;
	}

	z_stream stream;
	memset(&stream, 0, sizeof stream);
	if (deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
	{
		return false;
	}

	const size_t bound = (size_t)deflateBound(&stream, (uLong)data.len);
	uint8_t* buf = (uint8_t*)dd_arena_alloc(arena, bound > 0 ? bound : 1u, 8);
	if (buf == NULL)
	{
		deflateEnd(&stream);
		return false;
	}

	stream.next_in = data.p;
	stream.avail_in = (uInt)data.len;
	stream.next_out = buf;
	stream.avail_out = (uInt)bound;

	const bool finished = deflate(&stream, Z_FINISH) == Z_STREAM_END;
	const size_t total = (size_t)stream.total_out;
	deflateEnd(&stream);
	if (!finished)
	{
		return false;
	}

	*out = (dd_view_u8){buf, total};
	return true;
}

web_crash_destination iw3_crash_report_destination(void)
{
	web_crash_destination dest;
	memset(&dest, 0, sizeof dest);
	dest.host = iw3_cs("diffractor.com");
	dest.product = iw3_cs("ImageWalker");
	dest.app_stem = iw3_cs("imagewalker30");
	dest.deflate.compress = iw3_deflate_raw;
	dest.alloc = iw3_alloc();
	return dest;
}

dd_string iw3_crash_report_text(bool reports, dd_slice_u8 out)
{
	if (out.len == 0)
	{
		return iw3_string_empty();
	}

	const char* config = iw3_debug_build() ? "debug" : "release";
	size_t run_len = 0;
	char run_buf[512];
	if (web_crash_run_text(iw3_app_version_text(), iw3_string_empty(), reports, dd_slice_of(run_buf, sizeof run_buf),
	                       &run_len) != DD_OK)
	{
		run_len = 0;
	}

	const dd_string os_name = sys_os_name();
	char user_buf[256];
	dd_string user_name = iw3_string_empty();
	(void)sys_user_name(dd_slice_of(user_buf, sizeof user_buf), &user_name);
	const uint32_t id_crc = crc32c_bytes(dd_string_bytes(user_name));

	char full_buf[1024];
	const int n = snprintf(full_buf, sizeof full_buf, "%.*s\nSystem: %.*s %zu-bit %s\nId: %08" PRIx32, (int)run_len,
	                       run_buf, (int)os_name.len, (const char*)os_name.p, sizeof(void*) * 8u, config, id_crc);
	if (n <= 0)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	const size_t len = (size_t)n < sizeof full_buf ? (size_t)n : sizeof full_buf - 1u;
	return iw3_text_copy(out, (dd_string){(const uint8_t*)full_buf, len});
}

void iw3_keep_crash_report_text(bool reports)
{
	if (iw3_store_build())
	{
		return;
	}
	char buf[1024];
	const dd_string text = iw3_crash_report_text(reports, dd_slice_of(buf, sizeof buf));
	sys_crash_set_text(text);
}

void iw3_collect_crash_reports(web_crash_reports* reports, const web_crash_policy* policy)
{
	LD_CHECK(reports != NULL);
	LD_CHECK(policy != NULL);

	if (iw3_store_build() || reports->len == 0)
	{
		return;
	}

	sys_mutex_lock_exclusive(&g_collected_mutex);
	web_crash_reports_free(&g_collected_reports);
	g_collected_reports = *reports;
	memset(reports, 0, sizeof *reports);
	g_collected_policy = *policy;
	sys_mutex_unlock_exclusive(&g_collected_mutex);
}

size_t iw3_send_collected_crash_reports(void)
{
	if (iw3_store_build())
	{
		return 0;
	}

	web_crash_reports reports;
	web_crash_policy policy;

	sys_mutex_lock_exclusive(&g_collected_mutex);
	reports = g_collected_reports;
	memset(&g_collected_reports, 0, sizeof g_collected_reports);
	policy = g_collected_policy;
	sys_mutex_unlock_exclusive(&g_collected_mutex);

	if (reports.len == 0)
	{
		return 0;
	}

	policy.online = web_is_online();
	const web_crash_destination dest = iw3_crash_report_destination();
	size_t sent = 0;
	(void)web_crash_send(&reports, &policy, &dest, &sent, NULL);
	web_crash_reports_free(&reports);
	return sent;
}
