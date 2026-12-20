// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Shared display formatting used by the canvas, details columns, and status strip.

#ifndef IW3_APP_TEXT_H
#define IW3_APP_TEXT_H

#include "files.h"
#include "iw3_base.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* Formats bytes as "0 bytes", "1.2 KB", "1.2 MB", "1.2 GB", or "1.2 TB" into out. */
dd_string iw3_format_size(uint64_t bytes, dd_slice_u8 out);

/* Formats a photo's file type from its extension ("JPG image", or "Image" if none) into out. */
dd_string iw3_format_file_type(dd_string path, dd_slice_u8 out);

/* Formats an item's type ("File folder", "JPG image", "EXT file", or "File") into out. */
dd_string iw3_format_item_type(dd_string path, iw3_item_kind kind, dd_slice_u8 out);

/* Formats a UTC timestamp (100-ns intervals since 1601) in local time as "YYYY-MM-DD HH:MM" into out. */
dd_string iw3_format_modified(int64_t utc_time, dd_slice_u8 out);

/* Formats "W x H" into out, or empty if width <= 0 or height <= 0. */
dd_string iw3_format_dimensions(int32_t width, int32_t height, dd_slice_u8 out);

/* Formats item counts ("1 image", "2 images, 1 video, 3 folders") into out. */
dd_string iw3_format_item_count(size_t images, size_t folders, size_t other_files, size_t videos, size_t audio,
                                dd_slice_u8 out);

/* Formats selection count ("2 of 30 items selected (27 images, 3 other files)") into out. */
dd_string iw3_format_selection_count(size_t selected, size_t images, size_t folders, size_t other_files, size_t videos,
                                     size_t audio, dd_slice_u8 out);

#ifdef __cplusplus
}
#endif

#endif
