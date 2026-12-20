// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: The application's colours: light or dark as the user chooses or as the system is set, or the system's own
// contrast theme, drawn by ImageWalker's views and installed as libdesktop's ui_theme for the chrome, controls and
// dialogs.

#ifndef IW3_APP_THEME_H
#define IW3_APP_THEME_H

#include "iw3_base.h"
#include "libdesktop/draw/color.h"
#include "libdesktop/ui/theme.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* The user's choice, in Options: the system's appearance, or always light or dark. */
typedef enum iw3_appearance
{
	IW3_APPEARANCE_SYSTEM = 0,
	IW3_APPEARANCE_LIGHT,
	IW3_APPEARANCE_DARK
} iw3_appearance;

/* What is shown: light, dark, or the system's contrast colours. */
typedef enum iw3_look
{
	IW3_LOOK_LIGHT = 0,
	IW3_LOOK_DARK,
	IW3_LOOK_CONTRAST
} iw3_look;

/* What each colour is for. */
typedef enum iw3_theme_role
{
	IW3_ROLE_WINDOW = 0,
	IW3_ROLE_WINDOW_TEXT,
	IW3_ROLE_FACE,
	IW3_ROLE_BAR,
	IW3_ROLE_SHADOW,
	IW3_ROLE_HIGHLIGHT,
	IW3_ROLE_HIGHLIGHT_TEXT,
	IW3_ROLE_GRAY_TEXT,
	IW3_ROLE_BUTTON_TEXT,
	IW3_ROLE_SCROLLBAR,
	IW3_ROLE_HOVER,
	IW3_ROLE_CHECKED,
	IW3_ROLE_WARNING_TEXT,
	IW3_ROLE_BUTTON
} iw3_theme_role;

/* What a choice shows on a system set as given: a contrast theme wins over any choice, as its colours are the
   user's own. */
static inline iw3_look iw3_theme_look_for(iw3_appearance choice, bool system_dark, bool high_contrast)
{
	if (high_contrast)
	{
		return IW3_LOOK_CONTRAST;
	}
	if (choice == IW3_APPEARANCE_SYSTEM)
	{
		return system_dark ? IW3_LOOK_DARK : IW3_LOOK_LIGHT;
	}
	return choice == IW3_APPEARANCE_DARK ? IW3_LOOK_DARK : IW3_LOOK_LIGHT;
}

/* Shows the choice: what it looks like on this system now becomes the colours every view and libdesktop's ui_theme
   draw with. Called again when the system's appearance changes, to follow it. UI thread. */
void iw3_theme_apply(iw3_appearance choice);
iw3_appearance iw3_theme_choice(void);
iw3_look iw3_theme_look(void);
bool iw3_theme_dark(void);

/* Packed 0xAABBGGRR colour for role in the current look or a given look. */
uint32_t iw3_theme_color_of(iw3_theme_role role);
uint32_t iw3_theme_color_for(iw3_look look, iw3_theme_role role);

/* draw_color for role in the current look. */
static inline draw_color iw3_theme_draw_color(iw3_theme_role role)
{
	return draw_color_from_color32(iw3_theme_color_of(role));
}

/* A splitter or handle as the pointer leaves it: pressed, under the pointer, or at rest. */
uint32_t iw3_theme_handle_color(bool hover, bool pressed, bool checked);

/* libdesktop's ui_theme for a look. */
ui_theme iw3_theme_palette(iw3_look look);

/* The active ui_theme table, valid for the process (updated on iw3_theme_apply). */
const ui_theme* iw3_theme_current(void);

#ifdef __cplusplus
}
#endif

#endif
