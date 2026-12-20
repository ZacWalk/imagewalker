// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: The light and dark palettes, the system's contrast colours, and installing whichever is shown (Theme.cpp).

#include "app_theme.h"

#include "libdesktop/platform/app.h"
#include "libdesktop/platform/system.h"

typedef struct iw3_theme_state
{
	iw3_appearance choice;
	iw3_look look;
	ui_theme current;
	bool initialized;
} iw3_theme_state;

static iw3_theme_state state = {IW3_APPEARANCE_SYSTEM, IW3_LOOK_LIGHT, {0}, false};

static inline uint32_t pack_rgba(uint32_t r, uint32_t g, uint32_t b, uint32_t a)
{
	return (r & 0xFFu) | ((g & 0xFFu) << 8) | ((b & 0xFFu) << 16) | ((a & 0xFFu) << 24);
}

static inline uint32_t pack_rgb(uint32_t r, uint32_t g, uint32_t b)
{
	return pack_rgba(r, g, b, 0xFFu);
}

uint32_t iw3_theme_color_for(iw3_look look, iw3_theme_role role)
{
	if (look == IW3_LOOK_CONTRAST)
	{
		switch (role)
		{
		case IW3_ROLE_WINDOW:
		case IW3_ROLE_BAR: return pf_system_color_value(PF_COLOR_WINDOW);
		case IW3_ROLE_WINDOW_TEXT:
		case IW3_ROLE_WARNING_TEXT: return pf_system_color_value(PF_COLOR_WINDOW_TEXT);
		case IW3_ROLE_FACE:
		case IW3_ROLE_HOVER:
		case IW3_ROLE_CHECKED:
		case IW3_ROLE_BUTTON: return pf_system_color_value(PF_COLOR_BUTTON_FACE);
		case IW3_ROLE_SHADOW:
		case IW3_ROLE_BUTTON_TEXT: return pf_system_color_value(PF_COLOR_BUTTON_TEXT);
		case IW3_ROLE_HIGHLIGHT: return pf_system_color_value(PF_COLOR_HIGHLIGHT);
		case IW3_ROLE_HIGHLIGHT_TEXT: return pf_system_color_value(PF_COLOR_HIGHLIGHT_TEXT);
		case IW3_ROLE_GRAY_TEXT: return pf_system_color_value(PF_COLOR_GRAY_TEXT);
		case IW3_ROLE_SCROLLBAR: return pf_system_color_value(PF_COLOR_SCROLLBAR);
		}
		return pf_system_color_value(PF_COLOR_WINDOW_TEXT);
	}

	/* Dark is Diffractor's: a mid-grey title and status bar round a darker view. */
	if (look == IW3_LOOK_DARK)
	{
		switch (role)
		{
		case IW3_ROLE_WINDOW: return pack_rgb(51u, 51u, 51u);
		case IW3_ROLE_WINDOW_TEXT:
		case IW3_ROLE_BUTTON_TEXT: return pack_rgb(238u, 238u, 238u);
		case IW3_ROLE_FACE: return pack_rgb(43u, 43u, 43u);
		case IW3_ROLE_BAR: return pack_rgb(102u, 102u, 102u);
		case IW3_ROLE_SHADOW: return pack_rgb(120u, 120u, 120u);
		case IW3_ROLE_HIGHLIGHT: return pack_rgb(0u, 120u, 212u);
		case IW3_ROLE_HIGHLIGHT_TEXT: return pack_rgb(255u, 255u, 255u);
		case IW3_ROLE_GRAY_TEXT: return pack_rgb(170u, 170u, 170u);
		case IW3_ROLE_SCROLLBAR: return pack_rgb(43u, 43u, 43u);
		case IW3_ROLE_HOVER: return pack_rgb(72u, 72u, 72u);
		case IW3_ROLE_CHECKED: return pack_rgb(38u, 84u, 120u);
		case IW3_ROLE_WARNING_TEXT: return pack_rgb(255u, 155u, 134u);
		case IW3_ROLE_BUTTON: return pack_rgb(68u, 68u, 68u);
		}
		return pack_rgb(0u, 0u, 0u);
	}

	switch (role)
	{
	case IW3_ROLE_WINDOW: return pack_rgb(255u, 255u, 255u);
	case IW3_ROLE_WINDOW_TEXT:
	case IW3_ROLE_BUTTON_TEXT: return pack_rgb(26u, 26u, 26u);
	case IW3_ROLE_FACE: return pack_rgb(243u, 243u, 243u);
	case IW3_ROLE_BAR: return pack_rgb(226u, 226u, 226u);
	case IW3_ROLE_SHADOW: return pack_rgb(150u, 150u, 150u);
	case IW3_ROLE_HIGHLIGHT: return pack_rgb(0u, 103u, 192u);
	case IW3_ROLE_HIGHLIGHT_TEXT: return pack_rgb(255u, 255u, 255u);
	case IW3_ROLE_GRAY_TEXT: return pack_rgb(104u, 104u, 104u);
	case IW3_ROLE_SCROLLBAR: return pack_rgb(232u, 232u, 232u);
	case IW3_ROLE_HOVER: return pack_rgb(229u, 241u, 251u);
	case IW3_ROLE_CHECKED: return pack_rgb(204u, 228u, 247u);
	case IW3_ROLE_WARNING_TEXT: return pack_rgb(176u, 48u, 32u);
	case IW3_ROLE_BUTTON: return pack_rgb(225u, 225u, 225u);
	}
	return pack_rgb(0u, 0u, 0u);
}

uint32_t iw3_theme_color_of(iw3_theme_role role)
{
	return iw3_theme_color_for(state.look, role);
}

uint32_t iw3_theme_handle_color(bool hover, bool pressed, bool checked)
{
	if (pressed)
	{
		return iw3_theme_color_of(IW3_ROLE_HIGHLIGHT);
	}
	if (hover)
	{
		return iw3_theme_color_of(IW3_ROLE_HOVER);
	}
	if (checked)
	{
		return iw3_theme_color_of(IW3_ROLE_CHECKED);
	}
	return iw3_theme_color_of(IW3_ROLE_FACE);
}

ui_theme iw3_theme_palette(iw3_look look)
{
	const bool is_dark = (look == IW3_LOOK_DARK);
	ui_theme t;
	ui_theme_defaults(is_dark, &t);

	const uint32_t c_window = iw3_theme_color_for(look, IW3_ROLE_WINDOW);
	const uint32_t c_window_text = iw3_theme_color_for(look, IW3_ROLE_WINDOW_TEXT);
	const uint32_t c_face = iw3_theme_color_for(look, IW3_ROLE_FACE);
	const uint32_t c_bar = iw3_theme_color_for(look, IW3_ROLE_BAR);
	const uint32_t c_shadow = iw3_theme_color_for(look, IW3_ROLE_SHADOW);
	const uint32_t c_highlight = iw3_theme_color_for(look, IW3_ROLE_HIGHLIGHT);
	const uint32_t c_highlight_text = iw3_theme_color_for(look, IW3_ROLE_HIGHLIGHT_TEXT);
	const uint32_t c_gray_text = iw3_theme_color_for(look, IW3_ROLE_GRAY_TEXT);
	const uint32_t c_button_text = iw3_theme_color_for(look, IW3_ROLE_BUTTON_TEXT);
	const uint32_t c_scrollbar = iw3_theme_color_for(look, IW3_ROLE_SCROLLBAR);
	const uint32_t c_hover = iw3_theme_color_for(look, IW3_ROLE_HOVER);

	t.dark = is_dark ? 1u : 0u;
	t.ground = c_window;
	t.panel = c_face;
	t.raised = is_dark ? pack_rgb(0x44u, 0x44u, 0x44u) : c_face;
	t.text = c_window_text;
	t.text_muted = c_gray_text;
	t.text_disabled = c_gray_text;
	t.accent = c_highlight;
	t.accent_text = c_highlight_text;
	t.button = is_dark ? pack_rgb(0x44u, 0x44u, 0x44u) : pack_rgb(225u, 225u, 225u);
	t.button_hover = c_hover;
	t.button_text = c_button_text;
	t.border = c_shadow;
	t.focus_ring = c_highlight;
	t.divider = c_bar;
	t.chrome = c_bar;
	t.selection = c_highlight;
	t.selection_text = c_highlight_text;
	t.hover = c_hover;
	t.edit = (look == IW3_LOOK_CONTRAST) ? c_window : is_dark ? pack_rgb(30u, 30u, 30u) : pack_rgb(250u, 250u, 250u);
	t.edit_text = (look == IW3_LOOK_CONTRAST) ? c_window_text
	              : is_dark                   ? pack_rgb(255u, 255u, 255u)
	                                          : pack_rgb(26u, 26u, 26u);
	t.caret = t.edit_text;
	t.popup = is_dark ? pack_rgb(0x44u, 0x44u, 0x44u) : c_face;
	t.popup_text = c_button_text;
	t.popup_border = c_shadow;
	t.tooltip = is_dark ? pack_rgb(0x33u, 0x33u, 0x33u) : c_face;
	t.tooltip_text = c_window_text;
	t.scroll_track = c_scrollbar;
	t.header = c_bar;
	t.header_text = c_window_text;
	t.section = is_dark ? pack_rgb(0x44u, 0x44u, 0x44u) : c_face;
	t.section_text = c_window_text;
	t.match = is_dark ? pack_rgb(0x66u, 0xCCu, 0xFFu) : c_highlight;
	t.warning = pack_rgb(0xCCu, 0x66u, 0x11u);
	t.error = pack_rgb(0xAAu, 0x22u, 0x11u);
	t.success = pack_rgb(0x2Eu, 0x8Bu, 0x33u);
	t.info = pack_rgb(0x11u, 0x77u, 0x99u);

	ui_theme_resolve(&t, &t);
	return t;
}

void iw3_theme_apply(iw3_appearance choice)
{
	state.choice = choice;
	const pf_appearance sys = pf_is_running() ? pf_system_appearance() : (pf_appearance){false, false, 0};
	state.look = iw3_theme_look_for(choice, sys.dark, sys.high_contrast);
	state.current = iw3_theme_palette(state.look);
	state.initialized = true;
}

iw3_appearance iw3_theme_choice(void)
{
	return state.choice;
}

iw3_look iw3_theme_look(void)
{
	return state.look;
}

bool iw3_theme_dark(void)
{
	return state.look == IW3_LOOK_DARK;
}

const ui_theme* iw3_theme_current(void)
{
	if (!state.initialized)
	{
		state.current = iw3_theme_palette(state.look);
		state.initialized = true;
	}
	return &state.current;
}
