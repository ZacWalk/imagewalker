// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Internal declarations shared between files.c, files_update.c, and metadata.c.

#ifndef IW3_FILES_INTERNAL_H
#define IW3_FILES_INTERNAL_H

#include "files.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* Opens path for reading as a sys_file. */
bool iw3_open_file_reader(dd_string path, sys_file* out);

/* Checks whether dimensions at bytes_per_pixel exceed the decode budget. */
bool iw3_exceeds_decode_budget(ld_size dimensions, size_t bytes_per_pixel);

/* Maps an ICC profile's colours to sRGB in place on pixels. */
void iw3_show_profile_as_srgb(dd_view_u8 icc_profile, iw3_image* pixels);

/* Scans in-memory still bytes into a packed lf_scan_parts block (*out). */
dd_status iw3_scan_memory(dd_view_u8 bytes, const dd_allocator* alloc, const lf_scan_parts** out, bool* allocated,
                          dd_error* error);

/* Path helpers. */
bool iw3_path_exists(dd_string path);

#ifdef __cplusplus
}
#endif

#endif
