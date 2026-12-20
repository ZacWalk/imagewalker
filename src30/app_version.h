// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: The application's version and build, and how they read.

#ifndef IW3_APP_VERSION_H
#define IW3_APP_VERSION_H

#include "iw3_base.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* Version and build strings for the current release. Static, valid for the process. */
dd_string iw3_app_version_text(void);
dd_string iw3_app_build_text(void);

typedef struct iw3_app_version
{
	int32_t major;
	int32_t minor;
	int32_t patch;
	int32_t build;
} iw3_app_version;

/* Parses 1 to 4 dot-separated non-negative version numbers, tolerating a leading 'v' and surrounding whitespace.
   Writes *out; returns false when text is empty or malformed. */
bool iw3_app_version_parse(dd_string text, iw3_app_version* out);

/* Compares a and b: negative, 0, or positive. */
int32_t iw3_app_version_compare(iw3_app_version a, iw3_app_version b);

/* Writes "major.minor.patch.build" into out and returns a view of it (without NUL). Reads v, writes out. */
dd_string iw3_app_version_to_string(iw3_app_version v, dd_slice_u8 out);

/* Formats the application version for display: "3.1.0.0" when short_text is true, or
   "Version: 3.1.0.0  |  <__DATE__>" when false. Writes out and returns a view of it. */
dd_string iw3_format_version(bool short_text, dd_slice_u8 out);

/* Build-variant predicates, defined in app_build_*.c chosen by CMake. */
bool iw3_package_updates(void);
bool iw3_store_build(void);
bool iw3_debug_build(void);

#ifdef __cplusplus
}
#endif

#endif
