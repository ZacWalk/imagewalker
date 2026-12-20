// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Application settings and configuration. Defines all persistent user preferences in iw3_settings,
// read and written through sys/settings.h on pf_settings() with ImageWalker 3.0's exact section and key names.

#ifndef IW3_APP_SETTINGS_H
#define IW3_APP_SETTINGS_H

#include "app_theme.h"
#include "iw3_base.h"
#include "libdesktop/sys/settings.h"

#ifdef __cplusplus
extern "C"
{
#endif

enum
{
	IW3_RECENT_TRANSFER_MAX = 20,
	IW3_SHORTCUT_MAX = 256,
	IW3_SHORT_TEXT_CAP = 64,
	IW3_DETAIL_ALL_KINDS = 0x1Fu
};

/* How the zoom navigator shows over a zoomed photo. Pinned keeps it at full strength; Options offers the other two. */
typedef enum iw3_zoom_navigator_mode
{
	IW3_ZOOM_NAVIGATOR_MODE_AUTO_HIDE = 0,
	IW3_ZOOM_NAVIGATOR_MODE_PINNED,
	IW3_ZOOM_NAVIGATOR_MODE_OFF
} iw3_zoom_navigator_mode;

typedef struct iw3_settings_convert
{
	int32_t jpeg_quality;
	int32_t webp_quality;
	bool webp_lossless;
	int32_t jxl_quality;
	bool jxl_lossless;
	int32_t avif_quality;
	bool avif_lossless;
} iw3_settings_convert;

typedef struct iw3_settings_edit
{
	int32_t jpeg_quality;
	int32_t webp_quality;
	bool webp_lossless;
	int32_t jxl_quality;
	bool jxl_lossless;
	int32_t avif_quality;
	bool avif_lossless;
	bool media_index_first;
	bool media_repair;
} iw3_settings_edit;

typedef struct iw3_settings
{
	/* [ImageWalker30] */
	bool show_tree;
	int32_t folder_tree_width;
	bool fit_image;
	bool verbose_metadata;
	int32_t splitter_position;
	uint32_t detail_kinds;
	bool show_other_screen;
	int32_t thumbnail_size;
	int32_t paste_image_format;
	bool photos_only;
	int32_t sort_field;
	bool show_mode_bar;
	bool open_destination_after_transfer;
	iw3_appearance appearance;
	char last_transfer_folder[IW3_PATH_CAP];
	char last_folder[IW3_PATH_CAP];
	bool check_for_updates;
	bool send_crash_reports;
	char available_version[IW3_SHORT_TEXT_CAP];
	int32_t min_show_update_day;
	bool first_run_today;
	bool first_run_ever;
	int32_t media_volume;
	bool media_muted;
	bool auto_play;
	bool auto_advance;
	bool resume_playback;
	int32_t repeat;
	char sound_device[IW3_LINE_CAP];
	iw3_zoom_navigator_mode zoom_navigator;

	/* [RecentTransferFolders] — iw3_array of dd_string (interned), up to IW3_RECENT_TRANSFER_MAX */
	iw3_array recent_transfer_folders;

	/* [Shortcuts] — iw3_array of dd_string (interned), up to IW3_SHORTCUT_MAX */
	iw3_array pinned_folders;

	/* [Convert] */
	iw3_settings_convert convert;

	/* [Edit] */
	iw3_settings_edit edit;
} iw3_settings;

/* The one static settings instance. Initialized to defaults on first call or after iw3_settings_reset().
   UI thread during startup/options; read-only fields may be read by workers after read. */
iw3_settings* iw3_setting(void);

/* Resets the static settings instance to first-run defaults (frees any existing arrays first).
   For startup and tests. UI thread. */
void iw3_settings_reset(void);

/* Reads settings from pf_settings(). With no run going (a test) pf_settings() is null: leaves defaults intact.
   UI thread. */
void iw3_settings_read(void);

/* Writes settings to pf_settings(). With no run going (a test) pf_settings() is null: does nothing.
   UI thread. */
void iw3_settings_write(void);

/* The folder beside the executable, where a portable ImageWalker keeps its settings. Writes into out. */
dd_string iw3_settings_folder(dd_slice_u8 out);

/* Overrides the folder where settings are stored (for tests). */
void iw3_settings_use_folder(dd_string folder, bool transient);

/* The active settings store, or NULL if an explicitly chosen store could not be opened. */
sys_settings* iw3_settings_store(void);

/* The INI file deletes nothing, so a section's numbered lists and keys are written empty instead. */
void iw3_settings_clear_section(dd_string section);

int32_t iw3_settings_item_scale_slider_position(const iw3_settings* self);
void iw3_settings_set_item_scale_position(iw3_settings* self, int32_t position);

#ifdef __cplusplus
}
#endif

#endif
