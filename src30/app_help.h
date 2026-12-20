// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Shows ImageWalker 3.0's help: the help pages the executable embeds are written to a folder in the user's
// cache and opened in the desktop's browser, the same on every system.

#ifndef IW3_APP_HELP_H
#define IW3_APP_HELP_H

#include "iw3_base.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* Writes the embedded help pages to a folder under base_folder named after their contents ("ImageWalker-help-<hash>"),
   unless an identical copy is already there, and writes the first page's path into out_path (setting *page_path).
   Returns DD_OK on success. */
dd_status iw3_help_prepare_pages_in(dd_string base_folder, dd_slice_u8 out_path, dd_string* page_path, dd_error* error);

/* Same as iw3_help_prepare_pages_in using the system's temporary folder (SYS_FOLDER_TEMP). */
dd_status iw3_help_prepare_pages(dd_slice_u8 out_path, dd_string* page_path, dd_error* error);

/* Prepares the help pages in the system temp folder and opens the first page in the desktop browser. */
bool iw3_help_show(dd_error* error);

#ifdef __cplusplus
}
#endif

#endif
