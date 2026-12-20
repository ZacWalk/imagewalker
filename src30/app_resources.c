// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: The application's embedded assets via sys_resource_bytes.

#include "app_resources.h"

#include "libdesktop/sys/resources.h"

dd_view_u8 iw3_load_app_resource(iw3_app_resource r)
{
	switch (r)
	{
	case IW3_RESOURCE_ICON_FONT: return sys_resource_bytes(iw3_cs("FluentSystemIcons-Resizable.ttf"));
	case IW3_RESOURCE_FILETYPE_AUDIO: return sys_resource_bytes(iw3_cs("audio.bmp"));
	case IW3_RESOURCE_FILETYPE_DOCUMENT: return sys_resource_bytes(iw3_cs("document.bmp"));
	case IW3_RESOURCE_FILETYPE_FOLDER: return sys_resource_bytes(iw3_cs("folder.bmp"));
	case IW3_RESOURCE_FILETYPE_OTHER: return sys_resource_bytes(iw3_cs("other.bmp"));
	case IW3_RESOURCE_FILETYPE_PHOTO: return sys_resource_bytes(iw3_cs("photo.bmp"));
	case IW3_RESOURCE_FILETYPE_VIDEO: return sys_resource_bytes(iw3_cs("video.bmp"));
	case IW3_RESOURCE_HELP_LIST: return sys_resource_bytes(iw3_cs("imagewalker30-help.txt"));
	}
	return iw3_bytes_empty();
}

dd_view_u8 iw3_resource_icon_font(void)
{
	return iw3_load_app_resource(IW3_RESOURCE_ICON_FONT);
}

dd_string iw3_resource_help_list(void)
{
	return sys_resource_text(iw3_cs("imagewalker30-help.txt"));
}
