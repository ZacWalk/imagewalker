// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: The application's version and build, including release-number parsing and comparison from Updates.cpp.

#include "app_version.h"

#include "libdesktop/text/strings.h"

#include <stdio.h>

dd_string iw3_app_version_text(void)
{
	return iw3_cs("3.1.0.0");
}

dd_string iw3_app_build_text(void)
{
	return iw3_cs("0");
}

bool iw3_app_version_parse(dd_string text, iw3_app_version* out)
{
	LD_CHECK(out != NULL);

	text = txt_str_trim(text);
	if (text.len > 0 && (text.p[0] == 'v' || text.p[0] == 'V'))
	{
		text.p += 1;
		text.len -= 1;
	}
	if (text.len == 0)
	{
		return false;
	}

	int32_t parts[4] = {0, 0, 0, 0};
	size_t count = 0;
	size_t pos = 0;

	while (pos <= text.len)
	{
		if (count >= 4u)
		{
			return false;
		}
		size_t dot = pos;
		while (dot < text.len && text.p[dot] != '.')
		{
			dot += 1;
		}
		const size_t seg_len = dot - pos;
		if (seg_len == 0)
		{
			return false;
		}

		uint64_t value = 0;
		for (size_t i = pos; i < dot; i++)
		{
			const uint8_t ch = text.p[i];
			if (ch < '0' || ch > '9')
			{
				return false;
			}
			value = value * 10u + (uint64_t)(ch - '0');
			if (value > (uint64_t)INT32_MAX)
			{
				return false;
			}
		}

		parts[count] = (int32_t)value;
		count += 1;

		if (dot >= text.len)
		{
			break;
		}
		pos = dot + 1;
	}

	out->major = parts[0];
	out->minor = parts[1];
	out->patch = parts[2];
	out->build = parts[3];
	return true;
}

int32_t iw3_app_version_compare(iw3_app_version a, iw3_app_version b)
{
	if (a.major != b.major)
	{
		return a.major < b.major ? -1 : 1;
	}
	if (a.minor != b.minor)
	{
		return a.minor < b.minor ? -1 : 1;
	}
	if (a.patch != b.patch)
	{
		return a.patch < b.patch ? -1 : 1;
	}
	if (a.build != b.build)
	{
		return a.build < b.build ? -1 : 1;
	}
	return 0;
}

dd_string iw3_app_version_to_string(iw3_app_version v, dd_slice_u8 out)
{
	char buf[64];
	const int n = snprintf(buf, sizeof buf, "%" PRId32 ".%" PRId32 ".%" PRId32 ".%" PRId32, v.major, v.minor, v.patch,
	                       v.build);
	if (n <= 0)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	const size_t len = (size_t)n < sizeof buf ? (size_t)n : sizeof buf - 1u;
	return iw3_text_copy(out, (dd_string){(const uint8_t*)buf, len});
}

dd_string iw3_format_version(bool short_text, dd_slice_u8 out)
{
	char buf[256];
	const dd_string ver = iw3_app_version_text();
	int n = 0;

	if (short_text)
	{
		n = snprintf(buf, sizeof buf, "%.*s", (int)ver.len, (const char*)ver.p);
	}
	else
	{
		n = snprintf(buf, sizeof buf, "Version: %.*s  |  %s", (int)ver.len, (const char*)ver.p, __DATE__);
	}

	if (n <= 0)
	{
		return iw3_text_copy(out, iw3_string_empty());
	}
	const size_t len = (size_t)n < sizeof buf ? (size_t)n : sizeof buf - 1u;
	return iw3_text_copy(out, (dd_string){(const uint8_t*)buf, len});
}
