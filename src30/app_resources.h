// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: The application's embedded assets - the Fluent UI icon font, file-type bitmaps, and the embedded help
// manifest - read from sys's embedded resource registry.

#ifndef IW3_APP_RESOURCES_H
#define IW3_APP_RESOURCES_H

#include "iw3_base.h"

#ifdef __cplusplus
extern "C"
{
#endif

typedef enum iw3_app_resource
{
	IW3_RESOURCE_ICON_FONT = 0,
	IW3_RESOURCE_FILETYPE_AUDIO,
	IW3_RESOURCE_FILETYPE_DOCUMENT,
	IW3_RESOURCE_FILETYPE_FOLDER,
	IW3_RESOURCE_FILETYPE_OTHER,
	IW3_RESOURCE_FILETYPE_PHOTO,
	IW3_RESOURCE_FILETYPE_VIDEO,
	IW3_RESOURCE_HELP_LIST
} iw3_app_resource;

/* Returns a view of the embedded resource bytes (static, valid for the process), or empty if not registered. */
dd_view_u8 iw3_load_app_resource(iw3_app_resource r);

dd_view_u8 iw3_resource_icon_font(void);
dd_string iw3_resource_help_list(void);

#ifdef __cplusplus
}
#endif

#endif
