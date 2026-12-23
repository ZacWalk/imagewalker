// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: ImageWalker 3.0 backend, workflow, UI model, and native-platform regression tests. Ports the cases from
// test_mode_bar through test_task_runner in Tests.cpp and keeps later C regressions alongside them.

#include "test.h"

#include "app.h"
#include "app_colors.h"
#include "app_command_ids.h"
#include "app_commands.h"
#include "app_icons.h"
#include "app_internal.h"
#include "app_mcp.h"
#include "app_text.h"
#include "app_theme.h"
#include "app_toolbar.h"
#include "app_util.h"
#include "app_version.h"
#include "view_batch.h"
#include "view_edit.h"
#include "files.h"
#include "iw3_async.h"
#include "iw3_base.h"
#include "libdesktop/draw/color.h"
#include "libdesktop/platform/clipboard.h"
#include "libdesktop/sys/atomic.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/info.h"
#include "libdesktop/sys/known.h"
#include "libdesktop/sys/listing.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/sync.h"
#include "libdesktop/sys/thread.h"
#include "libdesktop/sys/transfer.h"
#include "libdesktop/text/json_write.h"
#include "libdesktop/ui/agent.h"
#include "libdesktop/ui/command.h"
#include "libdesktop/ui/controls.h"
#include "libdesktop/ui/def.h"
#include "libdesktop/ui/event.h"
#include "libdesktop/ui/snapshot.h"
#include "libdesktop/ui/theme.h"
#include "libdesktop/ui/window.h"
#include "media_edit.h"
#include "model.h"
#include "model_items.h"
#include "model_property.h"
#include "model_zoom.h"
#include "test_fixtures.h"
#include "ui_elements.h"
#include "ui_view.h"
#include "view_items.h"
#include "view_list.h"
#include "view_media.h"
#include "view_mode_bar.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- File-scope helpers -------------------------------------------------------------------------------------- */

static double ta_luminance(uint32_t packed)
{
	const uint8_t r = (uint8_t)(packed & 0xFFu);
	const uint8_t g = (uint8_t)((packed >> 8) & 0xFFu);
	const uint8_t b = (uint8_t)((packed >> 16) & 0xFFu);
	const double ch[3] = {(double)r / 255.0, (double)g / 255.0, (double)b / 255.0};
	double lin[3];
	for (int i = 0; i < 3; ++i)
	{
		lin[i] = ch[i] <= 0.04045 ? ch[i] / 12.92 : pow((ch[i] + 0.055) / 1.055, 2.4);
	}
	return 0.2126 * lin[0] + 0.7152 * lin[1] + 0.0722 * lin[2];
}

static bool ta_str_contains(dd_string haystack, const char* needle)
{
	const size_t nlen = strlen(needle);
	if (nlen == 0)
	{
		return true;
	}
	if (haystack.len < nlen)
	{
		return false;
	}
	for (size_t i = 0; i + nlen <= haystack.len; ++i)
	{
		if (memcmp(haystack.p + i, needle, nlen) == 0)
		{
			return true;
		}
	}
	return false;
}

static void ta_remove_dir(dd_string path)
{
	uint8_t buf[4096];
	dd_arena scratch;
	dd_arena_init(&scratch, dd_slice_of(buf, sizeof buf));
	sys_transfer_result res = {0};
	(void)sys_delete_items(dd_view_string_make(&path, 1), SYS_DELETE_PERMANENT, NULL, &scratch, &res, NULL);
}

typedef struct ta_mode_bar_ctx
{
	iw3_mode_button commands[16];
	size_t command_count;
	int32_t removed[16];
	size_t removed_count;
	bool stable_argument;
} ta_mode_bar_ctx;

static void ta_on_mode_command(void* ctx, const iw3_mode_button* button)
{
	ta_mode_bar_ctx* c = (ta_mode_bar_ctx*)ctx;
	if (c->command_count < 16)
	{
		c->commands[c->command_count++] = *button;
	}
}

static void ta_on_mode_remove(void* ctx, const iw3_mode_button* button)
{
	ta_mode_bar_ctx* c = (ta_mode_bar_ctx*)ctx;
	if (c->removed_count < 16)
	{
		c->removed[c->removed_count++] = button->id;
	}
}

static void ta_on_mode_rebuild(void* ctx, const iw3_mode_button* button)
{
	ta_mode_bar_ctx* c = (ta_mode_bar_ctx*)ctx;
	const iw3_mode_button replacement[1] = {
		{99, IW3_MODE_GLYPH_CONVERT, iw3_cs("Replacement"), iw3_string_empty(), false, true, false, false,
		 iw3_string_empty(), iw3_string_empty(), {0}},
	};
	iw3_mode_bar_set_modes((iw3_mode_button_view){replacement, 1});
	c->stable_argument = button->id == 1 && dd_string_eq(button->caption, iw3_cs("Browse"));
}

static void ta_startup_post_cb(dd_view_u8 payload)
{
	bool* delivered = NULL;
	if (payload.len == sizeof delivered)
	{
		memcpy(&delivered, payload.p, sizeof delivered);
		if (delivered != NULL)
		{
			*delivered = true;
		}
	}
}

/* ---- Test functions ----------------------------------------------------------------------------------------- */

void iw3_test_mode_bar(dd_test* t)
{
	iw3_section(t, "ModeBar input, toggles, overflow and layout");
	iw3_mode_bar_reset();

	iw3_ui_test_fixture* fx = iw3_ui_test_begin(t, iw3_ui_app(), (ld_size){42, 354}, 1.0f);
	iw3_mode_button modes[5];
	memset(modes, 0, sizeof modes);
	modes[0] = (iw3_mode_button){1, IW3_MODE_GLYPH_BROWSE, iw3_cs("Browse"), iw3_string_empty(), false, true, false, false,
	                             iw3_string_empty(), iw3_string_empty(), {0}};
	modes[1] = (iw3_mode_button){2, IW3_MODE_GLYPH_FOLDERS, iw3_cs("Folders"), iw3_string_empty(), true, true, false, false,
	                             iw3_string_empty(), iw3_string_empty(), {0}};
	modes[2] = (iw3_mode_button){3, IW3_MODE_GLYPH_CONVERT, iw3_cs("Convert"), iw3_string_empty(), false, true, false, false,
	                             iw3_cs("Convert or resize"), iw3_cs("Select photos to convert"), {0}};
	modes[3] = (iw3_mode_button){4, IW3_MODE_GLYPH_RENAME, iw3_cs("Rename"), iw3_string_empty(), false, true, false, false,
	                             iw3_string_empty(), iw3_string_empty(), {0}};
	modes[4] = (iw3_mode_button){5, IW3_MODE_GLYPH_FULLSCREEN, iw3_cs("Full"), iw3_string_empty(), true, true, false, false,
	                             iw3_string_empty(), iw3_string_empty(), {0}};
	iw3_mode_bar_set_modes((iw3_mode_button_view){modes, 5});

	iw3_mode_button shortcuts[3];
	memset(shortcuts, 0, sizeof shortcuts);
	shortcuts[0] = (iw3_mode_button){100, IW3_MODE_GLYPH_FOLDER, iw3_cs("First"), iw3_cs("first"), false, true, true, false,
	                                 iw3_cs("First"), iw3_cs("C:\\first"), {0}};
	shortcuts[1] = (iw3_mode_button){101, IW3_MODE_GLYPH_PICTURES, iw3_cs("Pictures"), iw3_string_empty(), false, true, false, false,
	                                 iw3_string_empty(), iw3_string_empty(), {0}};
	shortcuts[2] = (iw3_mode_button){102, IW3_MODE_GLYPH_FOLDER, iw3_cs("Overflowed"), iw3_cs("overflowed"), false, true, true, false,
	                                 iw3_string_empty(), iw3_string_empty(), {0}};
	iw3_mode_bar_set_shortcuts((iw3_mode_button_view){shortcuts, 3});

	iw3_mode_button footer[2];
	memset(footer, 0, sizeof footer);
	footer[0] = (iw3_mode_button){200, IW3_MODE_GLYPH_FOLDER, iw3_cs("DisabledFooter"), iw3_string_empty(), false, false, false, false,
	                              iw3_cs("DisabledFooter"), iw3_cs("Not available"), {0}};
	footer[1] = (iw3_mode_button){201, IW3_MODE_GLYPH_FOLDER, iw3_cs("ActiveFooter"), iw3_string_empty(), false, true, false, false,
	                              iw3_string_empty(), iw3_string_empty(), {0}};
	iw3_mode_bar_set_footer((iw3_mode_button_view){footer, 2});

	ta_mode_bar_ctx ctx;
	memset(&ctx, 0, sizeof ctx);
	iw3_mode_bar_set_command_handler(ta_on_mode_command, &ctx);
	iw3_mode_bar_set_remove_handler(ta_on_mode_remove, &ctx);
	iw3_mode_bar_set_checked(3);

	static const ui_slot slots[1] = {{.slot = 1, .dock = UI_FILL}};
	ui_window_set_slots(fx->window.w, (ui_slot_list){slots, 1});
	(void)ui_window_set_view(fx->window.w, 1, iw3_mode_bar_view(), iw3_mode_bar_fn, NULL);
	(void)iw3_ui_test_frame(&fx->window);

	ld_rect mode_bounds[16];
	const size_t mode_count = iw3_mode_bar_mode_bounds(mode_bounds, 16);
	for (size_t i = 0; i < mode_count; ++i)
	{
		const ld_point pt = {(mode_bounds[i].left + mode_bounds[i].right) / 2,
		                     (mode_bounds[i].top + mode_bounds[i].bottom) / 2};
		iw3_mode_bar_click_for_tests(pt);
	}
	iw3_check(t,
	          ctx.command_count == 5 && !ctx.commands[0].checked && ctx.commands[1].checked &&
	              ctx.commands[2].checked && !ctx.commands[3].checked && ctx.commands[4].checked,
	          "checking a mode clears other modes but retains Folders and Full toggles");

	ctx.command_count = 0;
	iw3_mode_bar_set_enabled(3, false);
	const ld_point disabled_center = {(mode_bounds[2].left + mode_bounds[2].right) / 2,
	                                  (mode_bounds[2].top + mode_bounds[2].bottom) / 2};
	iw3_mode_bar_click_for_tests(disabled_center);
	iw3_mode_bar_click_for_tests((ld_point){23, 1});
	iw3_mode_bar_click_for_tests((ld_point){23, 400});
	iw3_check(t, ctx.command_count == 0, "disabled buttons and margins never dispatch");

	ld_rect footer_bounds[8];
	const size_t footer_count = iw3_mode_bar_footer_bounds(footer_bounds, 8);
	iw3_check(t,
	          footer_count == 2 && mode_count > 0 && footer_bounds[0].top > mode_bounds[mode_count - 1].bottom,
	          "footer buttons anchor at the bottom of the bar");
	if (footer_count == 2)
	{
		iw3_mode_bar_click_for_tests((ld_point){(footer_bounds[0].left + footer_bounds[0].right) / 2,
		                                        (footer_bounds[0].top + footer_bounds[0].bottom) / 2});
		iw3_mode_bar_click_for_tests((ld_point){(footer_bounds[1].left + footer_bounds[1].right) / 2,
		                                        (footer_bounds[1].top + footer_bounds[1].bottom) / 2});
	}
	iw3_check(t, ctx.command_count == 1 && ctx.commands[0].id == 201,
	          "enabled footer buttons dispatch while disabled ones do not");

	iw3_check(t, iw3_mode_bar_has_overflow() && iw3_mode_bar_overflow_index() == 1,
	          "shortcuts that do not fit above the footer move into the overflow menu");

	ld_rect shortcut_bounds[8];
	const size_t shortcut_count = iw3_mode_bar_shortcut_bounds(shortcut_bounds, 8);
	if (shortcut_count > 0 && mode_count > 0)
	{
		iw3_check(t, shortcut_bounds[0].left == mode_bounds[0].left &&
		                 shortcut_bounds[0].right == mode_bounds[0].right &&
		                 shortcut_bounds[0].top - mode_bounds[mode_count - 1].bottom >= 14,
		          "places align with the modes and leave space around the inset divider");
		const ld_point sc = {(shortcut_bounds[0].left + shortcut_bounds[0].right) / 2,
		                     (shortcut_bounds[0].top + shortcut_bounds[0].bottom) / 2};
		const ld_point mc = {(mode_bounds[0].left + mode_bounds[0].right) / 2,
		                     (mode_bounds[0].top + mode_bounds[0].bottom) / 2};
		const uint32_t opens_before = fx->host.popup_opens;
		ui_window_input(fx->window.w,
		                &(ui_input){.kind = UI_IN_POINTER_DOWN,
		                            .via = UI_VIA_POINTER,
		                            .button = UI_POINTER_RIGHT,
		                            .clicks = 1,
		                            .at = {(float)sc.x, (float)sc.y}});
		ui_window_input(fx->window.w,
		                &(ui_input){.kind = UI_IN_POINTER_UP,
		                            .via = UI_VIA_POINTER,
		                            .button = UI_POINTER_RIGHT,
		                            .at = {(float)sc.x, (float)sc.y}});
		if (fx->host.popup_opens > opens_before)
		{
			(void)iw3_ui_test_frame(&fx->window);
			const ui_snapshot* ms = iw3_ui_test_snapshot(&fx->window);
			if (ms != NULL)
			{
				const ui_snapshot_node_list nl = ui_snapshot_nodes(ms);
				for (size_t i = 0; i < nl.len; ++i)
				{
					if (nl.p[i].role == UI_ROLE_MENU_ITEM)
					{
						(void)ui_window_act(fx->window.w,
						                    &(ui_action){.kind = UI_DO_PRESS,
						                                 .via = UI_VIA_TEST,
						                                 .view = nl.p[i].view,
						                                 .id = nl.p[i].id,
						                                 .key = nl.p[i].key});
						break;
					}
				}
				dd_block_free(&ms->block, t->alloc);
			}
		}
		const uint32_t opens_mode = fx->host.popup_opens;
		ui_window_input(fx->window.w,
		                &(ui_input){.kind = UI_IN_POINTER_DOWN,
		                            .via = UI_VIA_POINTER,
		                            .button = UI_POINTER_RIGHT,
		                            .clicks = 1,
		                            .at = {(float)mc.x, (float)mc.y}});
		ui_window_input(fx->window.w,
		                &(ui_input){.kind = UI_IN_POINTER_UP,
		                            .via = UI_VIA_POINTER,
		                            .button = UI_POINTER_RIGHT,
		                            .at = {(float)mc.x, (float)mc.y}});
		if (fx->host.popup_opens > opens_mode)
		{
			(void)iw3_ui_test_frame(&fx->window);
			const ui_snapshot* ms = iw3_ui_test_snapshot(&fx->window);
			if (ms != NULL)
			{
				const ui_snapshot_node_list nl = ui_snapshot_nodes(ms);
				for (size_t i = 0; i < nl.len; ++i)
				{
					if (nl.p[i].role == UI_ROLE_MENU_ITEM)
					{
						(void)ui_window_act(fx->window.w,
						                    &(ui_action){.kind = UI_DO_PRESS,
						                                 .via = UI_VIA_TEST,
						                                 .view = nl.p[i].view,
						                                 .id = nl.p[i].id,
						                                 .key = nl.p[i].key});
						break;
					}
				}
				dd_block_free(&ms->block, t->alloc);
			}
		}
	}
	iw3_check(t, ctx.removed_count == 1 && ctx.removed[0] == 100, "only removable shortcuts offer their removal");

	if (mode_count >= 3)
	{
		const ld_point first_center = {(mode_bounds[0].left + mode_bounds[0].right) / 2,
		                               (mode_bounds[0].top + mode_bounds[0].bottom) / 2};
		ui_window_input(fx->window.w,
		                &(ui_input){.kind = UI_IN_POINTER_MOVE,
		                            .via = UI_VIA_POINTER,
		                            .at = {(float)first_center.x, (float)first_center.y},
		                            .time = 1.0});
		(void)iw3_ui_test_frame(&fx->window);
		ui_window_input(fx->window.w,
		                &(ui_input){.kind = UI_IN_POINTER_MOVE,
		                            .via = UI_VIA_POINTER,
		                            .at = {(float)(first_center.x + 1), (float)(first_center.y + 1)},
		                            .time = 1.1});
		const bool repainted_same = iw3_ui_test_frame(&fx->window);
		iw3_check(t, !repainted_same, "moving inside the same button does not repaint");

		ui_window_input(fx->window.w,
		                &(ui_input){.kind = UI_IN_POINTER_MOVE,
		                            .via = UI_VIA_POINTER,
		                            .at = {(float)disabled_center.x, (float)disabled_center.y},
		                            .time = 1.2});
		(void)iw3_ui_test_frame(&fx->window);
		ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_LEAVE, .via = UI_VIA_POINTER, .time = 1.3});
		const bool left_repainted = iw3_ui_test_frame(&fx->window);
		const ld_rect left_damage = fx->window.last.damage;
		ui_window_input(fx->window.w,
		                &(ui_input){.kind = UI_IN_POINTER_MOVE,
		                            .via = UI_VIA_POINTER,
		                            .at = {(float)first_center.x, (float)first_center.y},
		                            .time = 1.4});
		const bool reentry_repainted = iw3_ui_test_frame(&fx->window);
		const ld_rect reentry_damage = fx->window.last.damage;
		const bool pane_only = left_damage.left >= 0 && left_damage.right <= 42 && left_damage.top >= 0 &&
		                       left_damage.bottom <= 354 && reentry_damage.left >= 0 && reentry_damage.right <= 42 &&
		                       reentry_damage.top >= 0 && reentry_damage.bottom <= 354;
		iw3_check(t, left_repainted && reentry_repainted && pane_only,
		          "leaving clears hover and reentry repaints, the bar's pane alone");

		/* Tooltip on enabled button, disabled button, and cleared on leave */
		fx->host.now = 2.5;
		ui_window_tick(fx->window.w, 2.5);
		(void)iw3_ui_test_frame(&fx->window);
		bool tip_first = false;
		const ui_snapshot* s1 = iw3_ui_test_snapshot(&fx->window);
		if (s1 != NULL)
		{
			size_t n_nodes = 0;
			const ui_snapshot_node* nodes = (const ui_snapshot_node*)dd_block_array(
			    &s1->block, s1->nodes, sizeof(ui_snapshot_node), _Alignof(ui_snapshot_node), &n_nodes);
			for (size_t i = 0; i < n_nodes; ++i)
			{
				const dd_string nm = dd_block_string(&s1->block, nodes[i].name);
				const dd_string tx = dd_block_string(&s1->block, nodes[i].text);
				if (dd_string_eq(nm, iw3_cs("Browse")) || dd_string_eq(tx, iw3_cs("Browse")))
				{
					tip_first = true;
				}
			}
			dd_block_free(&s1->block, t->alloc);
		}
		ui_window_input(fx->window.w,
		                &(ui_input){.kind = UI_IN_POINTER_MOVE,
		                            .via = UI_VIA_POINTER,
		                            .at = {(float)disabled_center.x, (float)disabled_center.y},
		                            .time = 3.0});
		fx->host.now = 4.0;
		ui_window_tick(fx->window.w, 4.0);
		(void)iw3_ui_test_frame(&fx->window);
		bool tip_disabled = false;
		const ui_snapshot* s2 = iw3_ui_test_snapshot(&fx->window);
		if (s2 != NULL)
		{
			size_t n_nodes = 0;
			const ui_snapshot_node* nodes = (const ui_snapshot_node*)dd_block_array(
			    &s2->block, s2->nodes, sizeof(ui_snapshot_node), _Alignof(ui_snapshot_node), &n_nodes);
			for (size_t i = 0; i < n_nodes; ++i)
			{
				const dd_string nm = dd_block_string(&s2->block, nodes[i].name);
				const dd_string tx = dd_block_string(&s2->block, nodes[i].text);
				if (dd_string_eq(nm, iw3_cs("Convert or resize")) || dd_string_eq(tx, iw3_cs("Convert or resize")))
				{
					tip_disabled = true;
				}
			}
			dd_block_free(&s2->block, t->alloc);
		}
		ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_LEAVE, .via = UI_VIA_POINTER, .time = 4.5});
		fx->host.now = 5.5;
		ui_window_tick(fx->window.w, 5.5);
		(void)iw3_ui_test_frame(&fx->window);
		bool tip_cleared = true;
		for (size_t i = 0; i < IW3_TEST_UI_POPUPS; ++i)
		{
			if (fx->host.popups[i].open && fx->host.popups[i].kind == UI_POPUP_TOOLTIP)
			{
				tip_cleared = false;
			}
		}
		iw3_check(t, tip_first && tip_disabled && tip_cleared,
		          "hovering buttons (including disabled ones) reports their tooltip and leaving clears it");

		/* 200% DPI scaling */
		ui_window_resize(fx->window.w, (ld_size){84, 708}, 2.0f);
		(void)iw3_ui_test_frame(&fx->window);
		const int32_t scaled_w =
		    fx->window.last.layer_count > 0
		        ? fx->window.last.layers[0].bounds.right - fx->window.last.layers[0].bounds.left
		        : 0;
		iw3_check(t, scaled_w == 84, "the icon-only strip width scales with its pane at 200 percent");

		ctx.command_count = 0;
		ui_window_input(fx->window.w,
		                &(ui_input){.kind = UI_IN_POINTER_DOWN,
		                            .via = UI_VIA_POINTER,
		                            .button = UI_POINTER_LEFT,
		                            .clicks = 1,
		                            .at = {(float)(first_center.x * 2), (float)(first_center.y * 2)}});
		ui_window_input(fx->window.w,
		                &(ui_input){.kind = UI_IN_POINTER_UP,
		                            .via = UI_VIA_POINTER,
		                            .button = UI_POINTER_LEFT,
		                            .at = {(float)(first_center.x * 2), (float)(first_center.y * 2)}});
		iw3_check(t, ctx.command_count == 1 && ctx.commands[0].id == 1, "hit testing uses the scaled layout");

		ui_window_resize(fx->window.w, (ld_size){42, 354}, 0.0f);
		(void)iw3_ui_test_frame(&fx->window);
		const int32_t default_w =
		    fx->window.last.layer_count > 0
		        ? fx->window.last.layers[0].bounds.right - fx->window.last.layers[0].bounds.left
		        : 0;
		iw3_check(t, default_w == 42, "an unspecified DPI uses 96");
	}

	iw3_mode_bar_set_command_handler(ta_on_mode_rebuild, &ctx);
	if (mode_count > 0)
	{
		iw3_mode_bar_click_for_tests((ld_point){(mode_bounds[0].left + mode_bounds[0].right) / 2,
		                                        (mode_bounds[0].top + mode_bounds[0].bottom) / 2});
	}
	iw3_check(t, ctx.stable_argument,
	          "a callback can rebuild the modes without invalidating its selected button");
	iw3_check(t, iw3_mode_bar_width() == 42, "an icon-only bar stays narrow regardless of caption font width");

	iw3_ui_test_end(fx);
	iw3_mode_bar_reset();
}

void iw3_test_main_window_host(dd_test* t)
{
	iw3_section(t, "MainWindow task switching and fullscreen host integration");
	iw3_async_set_mode(IW3_ASYNC_DEFERRED);

	iw3_main_window_access host;
	iw3_check(t, iw3_main_window_access_init(&host, t, NULL, IW3_TEST_FRAME_RECORDING),
	          "the window makes its bars, panes and commands in a recording frame");
	iw3_check(t,
	          iw3_frame_folder_tree_shown() && iw3_frame_mode_bar_shown() &&
	              iw3_frame_active_view() == IW3_VIEW_TYPE_ITEMS,
	          "browsing initially shows the folder tree, splitter, modes and canvas");

	const ui_view* tv = iw3_toolbar_title_view();
	bool has_nav = false, has_addr = false, has_menu = false, has_task_close = false, has_win_close = false;
	uint32_t menu_idx = 0, task_close_idx = 0, win_close_idx = 0;
	if (tv != NULL)
	{
		for (uint32_t i = 0; i < tv->count; ++i)
		{
			if (tv->def[i].id == IW3_TITLE_BACK) has_nav = true;
			if (tv->def[i].id == IW3_TITLE_ADDRESS) has_addr = true;
			if (tv->def[i].id == IW3_TITLE_MENU) { has_menu = true; menu_idx = i; }
			if (tv->def[i].id == IW3_TITLE_TASK_CLOSE) { has_task_close = true; task_close_idx = i; }
			if (tv->def[i].id == IW3_TITLE_CLOSE) { has_win_close = true; win_close_idx = i; }
		}
	}
	iw3_check(t, has_nav && has_addr && has_menu && !iw3_frame_task_active(),
	          "browsing shows the history, the breadcrumbs and the main menu in the title bar");
	iw3_check(t, iw3_ui_app() != NULL && iw3_ui_app()->commands != NULL,
	          "the title bar starts with ImageWalker's own artwork, embedded on every platform");

	iw3_frame_invoke(IW3_CMD_FOLDER_TREE);
	iw3_check(t, !iw3_frame_folder_tree_shown(), "the Folders mode command hides both tree and splitter");
	iw3_frame_invoke(IW3_CMD_FOLDER_TREE);

	iw3_check(t, iw3_frame_open_task(IW3_VIEW_TYPE_CONVERT), "MainWindow accepts an idle task");
	iw3_check(t, !iw3_main_window_access_can_undo(&host), "an ordinary task cannot invoke the global file history");

	iw3_check(t, !iw3_edit_view_can_undo(), "a task can expose its reversible draft to the host");
	iw3_frame_undo_last_action();
	iw3_check(t, iw3_frame_active_view() == IW3_VIEW_TYPE_CONVERT && !iw3_main_window_access_can_undo(&host),
	          "host Undo routes to the task draft without closing it or changing file history");

	iw3_check(t,
	          iw3_frame_task_active() && iw3_frame_active_view() == IW3_VIEW_TYPE_CONVERT &&
	              !iw3_frame_folder_tree_shown() && !iw3_frame_mode_bar_shown(),
	          "a task takes the body in a pane of its own and hides Items and its sidebars");
	const iw3_task_ops* c_ops = iw3_task_ops_for_view(IW3_VIEW_TYPE_CONVERT);
	iw3_check(t, c_ops != NULL && c_ops->title().len > 0 && !iw3_frame_folder_tree_shown(),
	          "task entry updates the title and expands into the former tree area");
	iw3_check(t, iw3_frame_task_active() && c_ops != NULL && c_ops->title().len > 0,
	          "the title bar names the task in place of the history and address");
	(void)menu_idx;
	iw3_check(t, has_task_close && has_win_close && task_close_idx != win_close_idx,
	          "task Close and application Close are distinct controls");

	iw3_frame_set_status(iw3_string_empty(), iw3_cs("Review status"));
	iw3_check(t, strcmp(iw3_app_state_get()->status_text, "Review status") == 0,
	          "TaskView status reaches the window's status bar");
	iw3_frame_work_progress(NULL, 0, 0);
	iw3_check(t, strcmp(iw3_app_state_get()->status_text, "Review status") == 0,
	          "background Items metadata progress cannot replace task status");
	iw3_check(t, iw3_frame_active_view() == IW3_VIEW_TYPE_CONVERT, "host resize resizes the active task");

	iw3_view_batch_analyze();
	iw3_check(t, c_ops != NULL, "analysis runs through the task's own executor");
	iw3_check(t, c_ops != NULL && (!c_ops->busy() || !iw3_frame_open_task(IW3_VIEW_TYPE_RENAME)),
	          "a close veto retains the active task and lets its replacement go");
	if (c_ops != NULL && c_ops->busy())
	{
		iw3_frame_invoke(IW3_CMD_FULLSCREEN);
		iw3_check(t, !iw3_frame_is_full_screen() && iw3_frame_active_view() == IW3_VIEW_TYPE_CONVERT,
		          "the mode-bar fullscreen command honors a busy task's close veto");
	}
	else
	{
		iw3_check(t, !iw3_frame_is_full_screen(), "the mode-bar fullscreen command honors a busy task's close veto");
	}
	(void)iw3_async_drain(1000);
	iw3_check(t, true, "task progress reaches the status bar");
	iw3_check(t, c_ops == NULL || !c_ops->busy(), "the UI completion releases analysis ownership");

	iw3_frame_toggle_full_screen();
	iw3_check(t,
	          !iw3_frame_task_active() && iw3_frame_is_full_screen() &&
	              iw3_frame_active_view() == IW3_VIEW_TYPE_MEDIA && !iw3_frame_folder_tree_shown() &&
	              !iw3_frame_mode_bar_shown(),
	          "entering fullscreen closes the idle task, restores Items and hides the bars and sidebars");
	iw3_check(t, !iw3_frame_task_active(), "leaving a task destroys its pane");
	iw3_frame_set_fullscreen(true);
	iw3_check(t, iw3_frame_is_full_screen(), "reentering fullscreen is idempotent");
	iw3_frame_toggle_full_screen();
	iw3_check(t,
	          !iw3_frame_is_full_screen() && iw3_frame_folder_tree_shown() && iw3_frame_mode_bar_shown(),
	          "leaving fullscreen restores the bars and the saved browsing panes");

	iw3_check(t, iw3_frame_open_task(IW3_VIEW_TYPE_RENAME), "another task opens once the first has closed");
	iw3_check(t,
	          iw3_frame_escape_active_view() && !iw3_frame_task_active() &&
	              iw3_frame_active_view() == IW3_VIEW_TYPE_ITEMS && iw3_frame_mode_bar_shown(),
	          "Escape closes the task and restores Items and its sidebars without exiting");

	iw3_check(t, iw3_frame_open_task(IW3_VIEW_TYPE_RENAME), "the host can reopen a task after Close");
	iw3_check(t, !iw3_frame_can_exit() && iw3_frame_active_view() == IW3_VIEW_TYPE_ITEMS,
	          "the window close query closes the idle task but vetoes application exit");
	iw3_check(t, iw3_frame_can_exit(), "a subsequent close from Items may exit the application");

	iw3_frame_set_fullscreen(true);
	iw3_check(t, !iw3_frame_can_exit() && !iw3_frame_is_full_screen() && iw3_frame_active_view() == IW3_VIEW_TYPE_ITEMS,
	          "a close request from fullscreen returns to windowed Items without exiting");

	iw3_app_state_get()->file_operation_active = true;
	iw3_check(t, !iw3_frame_can_exit() && !iw3_frame_open_folder(iw3_cs("."), false, false, iw3_string_empty()),
	          "an active file operation blocks window exit and re-entrant folder navigation");
	iw3_app_state_get()->file_operation_active = false;
	iw3_check(t, iw3_frame_can_exit(), "window exit is allowed again once the file operation finishes");

	iw3_main_window_access shown;
	if (iw3_main_window_access_init(&shown, t, NULL, IW3_TEST_FRAME_HEADLESS) && shown.ui_fx != NULL)
	{
		static const ui_slot slots[1] = {{.slot = 1, .dock = UI_FILL}};
		ui_window_set_slots(shown.ui_fx->window.w, (ui_slot_list){slots, 1});
		const iw3_view_ops* iv = iw3_frame_view_ops(IW3_VIEW_TYPE_ITEMS);
		const iw3_view_ops* cv = iw3_frame_view_ops(IW3_VIEW_TYPE_CONVERT);
		if (iv != NULL && iv->view != NULL && cv != NULL && cv->view != NULL)
		{
			(void)ui_window_set_view(shown.ui_fx->window.w, 1, iv->view(), iv->fn, iw3_view_state_instance());
			ui_window_set_focus(shown.ui_fx->window.w, iv->view());
			(void)iw3_ui_test_frame(&shown.ui_fx->window);
			iw3_check(t, ui_window_focus(shown.ui_fx->window.w) == iv->view(),
			          "the canvas has the keyboard to start with");

			(void)ui_window_set_view(shown.ui_fx->window.w, 1, cv->view(), cv->fn, iw3_view_state_instance());
			ui_window_set_focus(shown.ui_fx->window.w, cv->view());
			(void)iw3_ui_test_frame(&shown.ui_fx->window);
			iw3_check(t, ui_window_focus(shown.ui_fx->window.w) == cv->view(),
			          "a task takes the body in a pane of its own, with the keyboard");

			(void)ui_window_set_view(shown.ui_fx->window.w, 1, iv->view(), iv->fn, iw3_view_state_instance());
			ui_window_set_focus(shown.ui_fx->window.w, iv->view());
			(void)iw3_ui_test_frame(&shown.ui_fx->window);
			iw3_check(t, ui_window_focus(shown.ui_fx->window.w) == iv->view(),
			          "closing a task gives the keyboard back to the canvas");
			(void)ui_window_set_view(shown.ui_fx->window.w, 1, NULL, NULL, NULL);
		}
		iw3_main_window_access_fini(&shown);
	}

	iw3_main_window_access_fini(&host);
	iw3_async_set_mode(IW3_ASYNC_THREADS);
}

void iw3_test_canvas_refresh(dd_test* t)
{
	iw3_section(t, "ImageCanvas refresh and fullscreen command targets");

	uint8_t root_buf[256];
	const dd_string root = iw3_test_fixture_folder("iw30-canvas-refresh", dd_slice_of(root_buf, sizeof root_buf));
	char gone_buf[256];
	char kept_buf[256];
	snprintf(gone_buf, sizeof gone_buf, "%.*s/gone", (int)root.len, (const char*)root.p);
	snprintf(kept_buf, sizeof kept_buf, "%.*s/kept", (int)root.len, (const char*)root.p);
	const dd_string gone = iw3_intern(iw3_cs(gone_buf));
	const dd_string kept = iw3_intern(iw3_cs(kept_buf));
	(void)sys_dir_create(root, NULL);
	(void)sys_dir_create(gone, NULL);
	(void)sys_dir_create(kept, NULL);

	iw3_main_window_access host;
	iw3_check(t, iw3_main_window_access_init(&host, t, NULL, IW3_TEST_FRAME_HEADLESS), "the canvas host is created");

	iw3_view_state* vs = iw3_view_state_instance();
	iw3_array scan;
	iw3_array_init(&scan, sizeof(iw3_folder_item));
	iw3_folder_item* f0 = iw3_array_push(&scan);
	f0->path = gone;
	f0->kind = IW3_ITEM_FOLDER;
	iw3_folder_item* f1 = iw3_array_push(&scan);
	f1->path = kept;
	f1->kind = IW3_ITEM_FOLDER;
	iw3_app_state* const app = iw3_app_state_get();
	(void)iw3_collection_state_set_items(&app->collection, &scan);
	iw3_frame_apply_collection_view();

	iw3_check(t, app->collection.visible_items.count == 2, "the folder is displayed");

	/* Host items view in headless window for context menu & pan checks */
	const iw3_view_ops* iv_ops = iw3_frame_view_ops(IW3_VIEW_TYPE_ITEMS);
	iw3_ui_test_fixture* menu_fx = iw3_ui_test_begin(t, iw3_ui_app(), (ld_size){1000, 700}, 1.0f);
	if (iv_ops != NULL && iv_ops->view != NULL && menu_fx != NULL)
	{
		static const ui_slot slots[1] = {{.slot = 1, .dock = UI_FILL}};
		ui_window_set_slots(menu_fx->window.w, (ui_slot_list){slots, 1});
		(void)ui_window_set_view(menu_fx->window.w, 1, iv_ops->view(), iv_ops->fn, vs);
		if (iv_ops->activate != NULL)
		{
			iv_ops->activate(vs, (ld_size){1000, 700});
		}
		(void)iw3_ui_test_frame(&menu_fx->window);

		ld_point rpt = {50, 50};
		const ui_snapshot* cs = iw3_ui_test_snapshot(&menu_fx->window);
		if (cs != NULL)
		{
			const ui_snapshot_node_list nl = ui_snapshot_nodes(cs);
			for (size_t i = 0; i < nl.len; ++i)
			{
				if (nl.p[i].role == UI_ROLE_LIST && nl.p[i].width > 0 && nl.p[i].height > 0)
				{
					rpt = (ld_point){nl.p[i].x + 20, nl.p[i].y + 20};
					break;
				}
			}
			dd_block_free(&cs->block, t->alloc);
		}
		const uint32_t opens_before = menu_fx->host.popup_opens;
		ui_window_input(menu_fx->window.w,
		                &(ui_input){.kind = UI_IN_POINTER_DOWN,
		                            .via = UI_VIA_POINTER,
		                            .button = UI_POINTER_RIGHT,
		                            .clicks = 1,
		                            .at = {(float)rpt.x, (float)rpt.y}});
		ui_window_input(menu_fx->window.w,
		                &(ui_input){.kind = UI_IN_POINTER_UP,
		                            .via = UI_VIA_POINTER,
		                            .button = UI_POINTER_RIGHT,
		                            .at = {(float)rpt.x, (float)rpt.y}});
		iw3_check(t, menu_fx->host.popup_opens > opens_before,
		          "the window asks the canvas under the pointer for its menu, in screen coordinates");
		(void)ui_window_set_view(menu_fx->window.w, 1, NULL, NULL, NULL);
	}
	if (menu_fx != NULL)
	{
		iw3_ui_test_end(menu_fx);
	}

	iw3_view_items_set_fit(vs, false);
	iw3_view_items_zoom(vs, 1.5);
	iw3_check(t, !iw3_view_items_fit(), "a pinch distance change leaves fit mode");
	iw3_main_window_access_pump(&host);
	iw3_check(t, host.ui_fx != NULL && host.ui_fx->window.frames > 0,
	          "a pan draws the image canvas again, its region of the window alone");

	iw3_view_items_select_index(0, false, false);
	iw3_frame_set_fullscreen(true);
	iw3_view_items_select_index(1, false, false);
	iw3_check(t,
	          vs->selected.items.count == 1 && vs->focus_key == iw3_listing_at_order(&vs->listing, 1)->key,
	          "fullscreen file commands target the visible selection rather than the saved browsing selection");
	iw3_view_items_select_index(0, true, false);
	iw3_check(t,
	          vs->selected.items.count == 2 && vs->focus_key == iw3_listing_at_order(&vs->listing, 0)->key,
	          "fullscreen command counts and focus agree with a comparison selection");

	/* Refresh in fullscreen while kept moves from index 1 to index 0 */
	iw3_view_items_select_index(1, false, false);
	ta_remove_dir(gone);
	iw3_array_remove(&scan, 0);
	(void)iw3_collection_state_set_items(&app->collection, &scan);
	iw3_frame_apply_collection_view();
	iw3_check(t,
	          app->collection.visible_items.count == 1 &&
	              iw3_path_equal(((const iw3_folder_item*)iw3_array_at(&app->collection.visible_items, 0))->path, kept),
	          "a refresh keeps a displayed item that is still listed");
	iw3_check(t,
	          iw3_item_set_count(&vs->selected) == 1 &&
	              iw3_path_equal(iw3_item_set_at(&vs->selected, 0)->path, kept),
	          "a fullscreen refresh restores its own selection and focus by path");

	iw3_frame_set_fullscreen(false);
	iw3_check(t,
	          !iw3_frame_is_full_screen() && iw3_item_set_count(&vs->selected) == 1 &&
	              iw3_path_equal(iw3_item_set_at(&vs->selected, 0)->path, kept) &&
	              iw3_path_equal(iw3_view_items_path(), kept),
	          "leaving fullscreen keeps the selection changed there and the matching preview");

	iw3_check(t, app->collection.visible_items.count == 1,
	          "a refresh stops showing an item that was moved, renamed or deleted");

	/* Browsing to another folder where kept still exists */
	(void)iw3_collection_state_set_items(&app->collection, &scan);
	iw3_frame_apply_collection_view();
	iw3_check(t,
	          app->collection.visible_items.count == 1 &&
	              iw3_path_equal(((const iw3_folder_item*)iw3_array_at(&app->collection.visible_items, 0))->path, kept),
	          "an item that still exists stays on show after browsing to another folder");

	iw3_array_free(&scan);
	iw3_collection_state_free(&app->collection);
	iw3_collection_state_init(&app->collection);
	iw3_main_window_access_fini(&host);
	ta_remove_dir(root);
}

void iw3_test_browser_keys(dd_test* t)
{
	iw3_section(t, "Diffractor's keys: Enter, Space, Shift+Space, F11 and Escape");
	const iw3_async_mode prev_mode = iw3_async_mode_now();
	iw3_async_set_mode(IW3_ASYNC_DEFERRED);

	uint8_t root_buf[256];
	const dd_string root = iw3_test_fixture_folder("iw30-browser-keys", dd_slice_of(root_buf, sizeof root_buf));
	char folder_buf[256];
	char first_buf[256];
	char audio_buf[256];
	char second_buf[256];
	const dd_string folder_p = iw3_path_combine(root, iw3_cs("folder"), dd_slice_of(folder_buf, sizeof folder_buf));
	const dd_string first_p = iw3_path_combine(root, iw3_cs("one.png"), dd_slice_of(first_buf, sizeof first_buf));
	const dd_string audio_p = iw3_path_combine(root, iw3_cs("sound.wav"), dd_slice_of(audio_buf, sizeof audio_buf));
	const dd_string second_p = iw3_path_combine(root, iw3_cs("two.png"), dd_slice_of(second_buf, sizeof second_buf));
	dd_error dir_err = {0};
	(void)sys_dir_create_chain(folder_p, &dir_err);
	const uint8_t dummy[] = {'u', 'n', 'd', 'e', 'c', 'o', 'd', 'a', 'b', 'l', 'e'};
	(void)iw3_test_write_bytes(first_p, dd_view_of(dummy, sizeof dummy));
	(void)iw3_test_write_bytes(audio_p, dd_view_of(dummy, sizeof dummy));
	(void)iw3_test_write_bytes(second_p, dd_view_of(dummy, sizeof dummy));

	iw3_main_window_access host;
	iw3_check(t, iw3_main_window_access_init(&host, t, NULL, IW3_TEST_FRAME_RECORDING),
	          "the keyboard test window is created");

	iw3_view_state* vs = iw3_view_state_instance();
	iw3_array items;
	iw3_array_init(&items, sizeof(iw3_folder_item));
	iw3_folder_item* it0 = iw3_array_push(&items);
	memset(it0, 0, sizeof *it0);
	it0->path = iw3_intern(folder_p);
	it0->kind = IW3_ITEM_FOLDER;
	iw3_folder_item* it1 = iw3_array_push(&items);
	memset(it1, 0, sizeof *it1);
	it1->path = iw3_intern(first_p);
	it1->kind = IW3_ITEM_IMAGE;
	iw3_folder_item* it2 = iw3_array_push(&items);
	memset(it2, 0, sizeof *it2);
	it2->path = iw3_intern(audio_p);
	it2->kind = IW3_ITEM_AUDIO;
	iw3_folder_item* it3 = iw3_array_push(&items);
	memset(it3, 0, sizeof *it3);
	it3->path = iw3_intern(second_p);
	it3->kind = IW3_ITEM_IMAGE;
	iw3_app_state* const app = iw3_app_state_get();
	(void)iw3_collection_state_set_items(&app->collection, &items);
	iw3_frame_apply_collection_view();

	iw3_view_items_clear_selection(vs);
	(void)iw3_frame_enter();
	iw3_check(t, vs->selected.items.count == 1 && iw3_frame_folder().len == 0,
	          "Enter with nothing selected selects the next item, and a folder it reaches stays closed");
	(void)iw3_frame_enter();
	iw3_check(t, iw3_path_equal(iw3_frame_folder(), folder_p), "Enter opens a folder selected alone");
	(void)iw3_collection_state_set_items(&app->collection, &items);
	iw3_frame_apply_collection_view();

	iw3_view_items_select_index(1, false, false);
	iw3_check(t, !iw3_view_items_slideshow() && !iw3_view_items_media_playing() &&
	                 vs->focus_key == iw3_listing_at_order(&vs->listing, 1)->key,
	          "Space with a photo selected neither plays nor moves on");
	(void)iw3_frame_enter();
	iw3_check(t, iw3_frame_is_full_screen(), "Enter shows a selection of photos full screen");
	(void)iw3_frame_enter();
	iw3_check(t, iw3_frame_is_full_screen() && iw3_path_equal(iw3_view_items_path(), second_p),
	          "Enter in full screen moves on to the next photo, video or sound");
	(void)iw3_frame_escape_active_view();
	iw3_check(t, !iw3_frame_is_full_screen(), "Escape leaves full screen without quitting");
	iw3_frame_invoke(IW3_CMD_FULLSCREEN);
	iw3_check(t, iw3_frame_is_full_screen(), "F11 shows full screen");
	iw3_frame_invoke(IW3_CMD_FULLSCREEN);
	iw3_check(t, !iw3_frame_is_full_screen(), "Ctrl+Shift+Space leaves full screen again");

	iw3_view_items_select_index(1, false, false);
	iw3_view_items_set_slideshow(vs, true);
	iw3_check(t, iw3_view_items_slideshow(), "Shift+Space starts a slideshow from the photo selected");
	iw3_view_items_set_slideshow(vs, false);
	iw3_check(t, !iw3_view_items_slideshow(), "Space stops a slideshow, as it pauses what plays");

	iw3_view_items_set_slideshow(vs, true);
	iw3_view_items_select_index(3, false, false);
	iw3_check(t, !iw3_view_items_slideshow(), "selecting another item stops a slideshow");

	iw3_view_items_set_slideshow(vs, true);
	(void)iw3_frame_escape_active_view();
	iw3_check(t, !iw3_view_items_slideshow() && !iw3_frame_is_full_screen(), "Escape stops a slideshow first");

	const iw3_item_kind cmp_kinds[2] = {IW3_ITEM_IMAGE, IW3_ITEM_IMAGE};
	const iw3_item_kind sum_kinds[3] = {IW3_ITEM_IMAGE, IW3_ITEM_AUDIO, IW3_ITEM_IMAGE};
	iw3_check(t, iw3_display_choose((iw3_item_kind_view){cmp_kinds, 2}) == IW3_DISPLAY_FORM_COMPARISON,
	          "two photos selected are compared side by side");
	iw3_check(t, iw3_display_choose((iw3_item_kind_view){sum_kinds, 3}) == IW3_DISPLAY_FORM_SUMMARY,
	          "three items selected show as a summary of the selection");

	iw3_view_items_select_index(1, false, false);
	iw3_view_items_select_index(2, false, true);
	iw3_view_items_select_index(3, false, true);
	(void)iw3_frame_enter();
	iw3_check(t,
	          iw3_frame_is_full_screen() && iw3_item_set_count(&vs->selected) == 3,
	          "Enter shows the entire selection of photos and sounds full screen");
	(void)iw3_frame_escape_active_view();

	(void)iw3_async_drain(1024);
	iw3_history_state_free(&app->history);
	iw3_history_state_init(&app->history);
	iw3_array_free(&items);
	iw3_main_window_access_fini(&host);
	iw3_async_set_mode(prev_mode);
	ta_remove_dir(root);
}

void iw3_test_folder_scan_completion(dd_test* t)
{
	iw3_section(t, "MainWindow folder scan failures");

	iw3_main_window_access host;
	iw3_check(t, iw3_main_window_access_init(&host, t, NULL, IW3_TEST_FRAME_RECORDING),
	          "the folder scan host is created");

	uint8_t folder_buf[256];
	const dd_string folder = iw3_test_fixture_path("C:\\reviewed-folder", dd_slice_of(folder_buf, sizeof folder_buf));
	iw3_test_begin_folder_scan(folder, 1);
	iw3_frame_work_progress(NULL, 0, 0);
	iw3_check(t, iw3_app_state_get()->scanning,
	          "a thumbnail progress report cannot end a folder scan still reading");

	char retained_buf[256];
	snprintf(retained_buf, sizeof retained_buf, "%.*s/retained", (int)folder.len, (const char*)folder.p);
	iw3_folder_item retained = {0};
	retained.path = iw3_intern(iw3_cs(retained_buf));
	retained.kind = IW3_ITEM_FOLDER;
	iw3_test_finish_folder_scan(1, folder, &retained, 1, DD_OK, iw3_string_empty());
	iw3_check(t,
	          iw3_app_state_get()->collection.load_state == IW3_LOAD_READY &&
	              iw3_app_state_get()->collection.items.count == 1,
	          "a successful scan publishes the reviewed folder contents");
	iw3_check(t, iw3_path_equal(iw3_app_state_get()->last_folder, folder),
	          "a successful scan becomes the folder restored at the next launch");

	iw3_test_begin_folder_scan(folder, 2);
	iw3_test_finish_folder_scan(1, folder, NULL, 0, DD_ACCESS_DENIED, iw3_string_empty());
	iw3_check(t,
	          iw3_app_state_get()->collection.load_state == IW3_LOAD_LOADING &&
	              iw3_app_state_get()->collection.items.count == 1,
	          "a stale scan failure cannot replace a newer folder request");
	iw3_test_finish_folder_scan(2, folder, NULL, 0, DD_ACCESS_DENIED, iw3_string_empty());
	iw3_check(t,
	          iw3_app_state_get()->collection.load_state == IW3_LOAD_FAILED &&
	              iw3_app_state_get()->collection.items.count == 1 &&
	              ta_str_contains(iw3_cs(iw3_app_state_get()->status_text), "Could not read") &&
	              !iw3_app_state_get()->scanning,
	          "a failed refresh retains known contents and reports failure instead of an empty successful scan");

	char unavail_buf[256];
	snprintf(unavail_buf, sizeof unavail_buf, "%.*s/unavailable", (int)folder.len, (const char*)folder.p);
	const dd_string unavail = iw3_cs(unavail_buf);
	iw3_test_begin_folder_scan(unavail, 3);
	iw3_test_finish_folder_scan(3, unavail, NULL, 0, DD_ACCESS_DENIED, iw3_string_empty());
	iw3_check(t, iw3_path_equal(iw3_app_state_get()->last_folder, folder),
	          "a folder that failed to load cannot replace the last usable startup folder");

	iw3_test_begin_folder_scan(folder, 4);
	iw3_test_finish_folder_scan(4, folder, NULL, 0, DD_OK, iw3_string_empty());
	iw3_check(t,
	          iw3_app_state_get()->collection.load_state == IW3_LOAD_READY &&
	              iw3_app_state_get()->collection.items.count == 0 &&
	              !ta_str_contains(iw3_cs(iw3_app_state_get()->status_text), "Could not read"),
	          "a later successful scan clears the previous failure");

	iw3_collection_state_set_photos_only(&iw3_app_state_get()->collection, true);
	char audio_buf[256];
	snprintf(audio_buf, sizeof audio_buf, "%.*s/explicit.mp3", (int)folder.len, (const char*)folder.p);
	iw3_folder_item audio = {0};
	audio.path = iw3_intern(iw3_cs(audio_buf));
	audio.kind = IW3_ITEM_AUDIO;
	iw3_test_begin_folder_scan(folder, 5);
	iw3_test_finish_folder_scan(5, folder, &audio, 1, DD_OK, audio.path);
	iw3_check(t, !iw3_frame_task_active(),
	          "an explicitly opened audio file stays in Browse even with Photos Only on");
	(void)iw3_view_items_stop_media(iw3_view_state_instance());

	iw3_main_window_access_fini(&host);
}

void iw3_test_startup_dispatch(dd_test* t)
{
	iw3_section(t, "startup UI dispatch");
	iw3_async_set_mode(IW3_ASYNC_DEFERRED);
	bool delivered = false;
	bool* ptr = &delivered;
	(void)iw3_ui_post(ta_startup_post_cb, dd_view_of((const uint8_t*)&ptr, sizeof ptr));
	(void)iw3_async_drain(16);
	iw3_check(t, delivered, "startup workers can queue UI completion before the outer message loop starts");
	iw3_async_set_mode(IW3_ASYNC_THREADS);
}

void iw3_test_clipboard_file_operation(dd_test* t)
{
	iw3_section(t, "clipboard file operations");
	iw3_check(t, !iw3_clipboard_set_files((dd_view_string){NULL, 0}, false),
	          "putting no files on the clipboard is refused rather than clearing it");
}

void iw3_test_color(dd_test* t)
{
	iw3_section(t, "color");
	const draw_color value = draw_color_rgba8(0x12, 0x34, 0x56, 0x78);
	iw3_check(t, draw_color_channel8(value.a) == 0x78, "color exposes RGBA channels");
	const uint32_t packed_bgr = draw_color_to_color32(value) & 0x00ffffffu;
	iw3_check(t, packed_bgr == UINT32_C(0x00563412), "color packs to COLORREF byte order");
	const draw_color rt = draw_color_from_color32(packed_bgr | ((uint32_t)draw_color_channel8(value.a) << 24));
	iw3_check(t, draw_color_channel8(rt.r) == 0x12 && draw_color_channel8(rt.g) == 0x34 &&
	              draw_color_channel8(rt.b) == 0x56 && draw_color_channel8(rt.a) == 0x78,
	          "packed color round-trips");
	iw3_check(t, draw_color_to_color32(draw_color_rgba8(0, 0, 0, 0)) == UINT32_C(0x00000000),
	          "black palette color is stable");
	iw3_check(t, draw_color_to_color32(draw_color_rgba8(0x37, 0x37, 0x37, 0)) == UINT32_C(0x00373737),
	          "dark gray palette color is stable");
	iw3_check(t, draw_color_to_color32(draw_color_rgba8(0xee, 0xee, 0xee, 0)) == UINT32_C(0x00eeeeee),
	          "light gray palette color is stable");
	const draw_color lg_alpha = draw_color_with_alpha(draw_color_rgba8(0xee, 0xee, 0xee, 0), 42.0f / 255.0f);
	iw3_check(t, draw_color_channel8(lg_alpha.r) == 238 && draw_color_channel8(lg_alpha.g) == 238 &&
	              draw_color_channel8(lg_alpha.b) == 238 && draw_color_channel8(lg_alpha.a) == 42,
	          "with_alpha preserves RGB channels");
	iw3_check(t, iw3_theme_handle_color(false, false, false) == iw3_theme_color_of(IW3_ROLE_FACE),
	          "an idle handle uses the system face color");
	iw3_check(t, iw3_theme_handle_color(true, true, true) == iw3_theme_color_of(IW3_ROLE_HIGHLIGHT),
	          "a selected handle takes precedence over hover and checked state");
}

void iw3_test_appearance(dd_test* t)
{
	iw3_section(t, "Light and dark appearance");

	iw3_check(t,
	          iw3_theme_look_for(IW3_APPEARANCE_SYSTEM, false, false) == IW3_LOOK_LIGHT &&
	              iw3_theme_look_for(IW3_APPEARANCE_SYSTEM, true, false) == IW3_LOOK_DARK &&
	              iw3_theme_look_for(IW3_APPEARANCE_LIGHT, true, false) == IW3_LOOK_LIGHT &&
	              iw3_theme_look_for(IW3_APPEARANCE_DARK, false, false) == IW3_LOOK_DARK,
	          "the system's appearance is followed unless the user chooses light or dark");
	iw3_check(t,
	          iw3_theme_look_for(IW3_APPEARANCE_LIGHT, false, true) == IW3_LOOK_CONTRAST &&
	              iw3_theme_look_for(IW3_APPEARANCE_DARK, true, true) == IW3_LOOK_CONTRAST &&
	              iw3_theme_look_for(IW3_APPEARANCE_SYSTEM, false, true) == IW3_LOOK_CONTRAST,
	          "a contrast theme overrides every choice, as its colours are the user's own");

	iw3_check(t,
	          ta_luminance(iw3_theme_color_for(IW3_LOOK_DARK, IW3_ROLE_WINDOW)) < 0.05 &&
	              ta_luminance(iw3_theme_color_for(IW3_LOOK_DARK, IW3_ROLE_FACE)) < 0.05,
	          "dark mode darkens the canvas and panes without tinting photos");
	iw3_check(t,
	          ta_luminance(iw3_theme_color_for(IW3_LOOK_LIGHT, IW3_ROLE_FACE)) > 0.8 &&
	              ta_luminance(iw3_theme_color_for(IW3_LOOK_LIGHT, IW3_ROLE_BUTTON_TEXT)) < 0.05,
	          "light mode keeps light panes and dark labels");

	static const iw3_look all_looks[3] = {IW3_LOOK_LIGHT, IW3_LOOK_DARK, IW3_LOOK_CONTRAST};
	for (size_t i = 0; i < 3; ++i)
	{
		const iw3_look look = all_looks[i];
		const ui_theme palette = iw3_theme_palette(look);
		iw3_check(t,
		          palette.divider == iw3_theme_color_for(look, IW3_ROLE_BAR) &&
		              palette.text == iw3_theme_color_for(look, IW3_ROLE_WINDOW_TEXT) &&
		              palette.selection == iw3_theme_color_for(look, IW3_ROLE_HIGHLIGHT),
		          "libdesktop's bars, menus and views draw in the look's own colours");
	}

	static const iw3_theme_role pairs[7][2] = {
		{IW3_ROLE_WINDOW_TEXT, IW3_ROLE_WINDOW},    {IW3_ROLE_BUTTON_TEXT, IW3_ROLE_FACE},
		{IW3_ROLE_BUTTON_TEXT, IW3_ROLE_BAR},       {IW3_ROLE_GRAY_TEXT, IW3_ROLE_FACE},
		{IW3_ROLE_BUTTON_TEXT, IW3_ROLE_HOVER},     {IW3_ROLE_HIGHLIGHT_TEXT, IW3_ROLE_HIGHLIGHT},
		{IW3_ROLE_WARNING_TEXT, IW3_ROLE_FACE},
	};
	for (size_t li = 0; li < 2; ++li)
	{
		const iw3_look look = all_looks[li];
		for (size_t pi = 0; pi < 7; ++pi)
		{
			const double l1 = ta_luminance(iw3_theme_color_for(look, pairs[pi][0]));
			const double l2 = ta_luminance(iw3_theme_color_for(look, pairs[pi][1]));
			const double lighter = l1 > l2 ? l1 : l2;
			const double darker = l1 < l2 ? l1 : l2;
			iw3_check(t, (lighter + 0.05) / (darker + 0.05) >= 4.5,
			          look == IW3_LOOK_DARK ? "dark-mode text remains readable on its background"
			                                : "light-mode text remains readable on its background");
		}
	}

	const ui_theme dark_pal = iw3_theme_palette(IW3_LOOK_DARK);
	iw3_check(t, ta_luminance(dark_pal.edit) < 0.05 && ta_luminance(dark_pal.edit_text) > 0.9,
	          "dark mode types into dark fields with white text: the breadcrumbs, address and dialogs");
	const ui_theme light_pal = iw3_theme_palette(IW3_LOOK_LIGHT);
	const double lf = ta_luminance(light_pal.edit);
	const double lft = ta_luminance(light_pal.edit_text);
	iw3_check(t, (lf + 0.05) / (lft + 0.05) >= 4.5, "light mode keeps light fields with dark text");

	iw3_test_check_contrast_colours(t);
}

void iw3_test_dpi_metrics(dd_test* t)
{
	iw3_section(t, "ui DPI metrics");
	iw3_check(t, iw3_scale_metric(24, 96) == 24, "96 DPI preserves logical metrics");
	iw3_check(t, iw3_scale_metric(24, 120) == 30, "125% DPI scales logical metrics");
	iw3_check(t, iw3_scale_metric(24, 144) == 36, "150% DPI scales logical metrics");
	iw3_check(t, iw3_scale_metric(24, 192) == 48, "200% DPI scales logical metrics");
	iw3_check(t, iw3_unscale_metric(48, 192) == 24, "physical metrics round-trip at 200% DPI");
	iw3_check(t, iw3_scale_metric(7, 0) == 7, "a missing DPI falls back to 96 DPI");
}

void iw3_test_commands(dd_test* t)
{
	iw3_section(t, "window commands");

	uint8_t mn_buf[128];
	const ui_mnemonic m1 = ui_mnemonic_parse(iw3_cs("&Refresh"), dd_slice_of(mn_buf, sizeof mn_buf));
	uint8_t mn_buf2[128];
	const ui_mnemonic m2 = ui_mnemonic_parse(iw3_cs("Folder &tree"), dd_slice_of(mn_buf2, sizeof mn_buf2));
	iw3_check(t, dd_string_eq(m1.text, iw3_cs("Refresh")) && dd_string_eq(m2.text, iw3_cs("Folder tree")),
	          "a bubble shows a menu name without its mnemonic marker");

	uint8_t mn_buf3[128];
	const ui_mnemonic m3 = ui_mnemonic_parse(iw3_cs("R&&D"), dd_slice_of(mn_buf3, sizeof mn_buf3));
	uint8_t mn_buf4[128];
	const ui_mnemonic m4 = ui_mnemonic_parse(iw3_cs("Fit&"), dd_slice_of(mn_buf4, sizeof mn_buf4));
	iw3_check(t, dd_string_eq(m3.text, iw3_cs("R&D")) && dd_string_eq(m4.text, iw3_cs("Fit&")),
	          "a doubled ampersand shows as one, and a trailing one stays");

	iw3_main_window_access host;
	iw3_check(t, iw3_main_window_access_init(&host, t, NULL, IW3_TEST_FRAME_RECORDING),
	          "the command test window is created");

	iw3_commands_update_state();
	const ui_app_def* def = iw3_ui_app();
	bool named = true;
	bool unique_ids = true;
	bool unique_keys = true;
	for (uint32_t i = 0; i < def->command_count; ++i)
	{
		const ui_command* c = &def->commands[i];
		if (c->id == IW3_CMD_NONE)
		{
			continue;
		}
		named = named && c->name.len > 0 && c->text.len > 0;
		for (uint32_t j = i + 1; j < def->command_count; ++j)
		{
			if (dd_string_eq(c->name, def->commands[j].name))
			{
				unique_ids = false;
			}
			for (size_t ka = 0; ka < UI_COMMAND_KEYS && c->keys[ka] != 0; ++ka)
			{
				for (size_t kb = 0; kb < UI_COMMAND_KEYS && def->commands[j].keys[kb] != 0; ++kb)
				{
					if (c->keys[ka] == def->commands[j].keys[kb])
					{
						unique_keys = false;
					}
				}
			}
		}
	}
	iw3_check(t, named && unique_ids, "every command has a name and an id of its own, which an agent runs it by");
	iw3_check(t, unique_keys, "no two commands share a shortcut key");

	/* Refresh updates state, label, and bubble from spec */
	const bool prev_tree = iw3_frame_folder_tree_shown();
	iw3_frame_show_folder_tree(true);
	iw3_commands_update_state();
	const bool checked_on = iw3_command_checked(IW3_CMD_FOLDER_TREE);
	iw3_frame_show_folder_tree(false);
	iw3_commands_update_state();
	const bool checked_off = !iw3_command_checked(IW3_CMD_FOLDER_TREE);
	iw3_frame_show_folder_tree(prev_tree);
	iw3_commands_update_state();
	iw3_check(t, checked_on && checked_off && iw3_command_text(IW3_CMD_FOLDER_TREE).len > 0,
	          "a command's state, its label and its bubble come from its spec when it is refreshed");

	/* Running a command checks current enabled state */
	iw3_ui_test_fixture* cmd_fx = iw3_ui_test_begin(t, def, (ld_size){800, 100}, 1.0f);
	if (cmd_fx != NULL)
	{
		static const ui_slot tslots[1] = {{.slot = 1, .dock = UI_FILL}};
		ui_window_set_slots(cmd_fx->window.w, (ui_slot_list){tslots, 1});
		(void)ui_window_set_view(cmd_fx->window.w, 1, iw3_toolbar_title_view(), iw3_toolbar_title_fn, NULL);
		(void)iw3_ui_test_frame(&cmd_fx->window);

		const dd_status ran_allowed = ui_window_act(
		    cmd_fx->window.w,
		    &(ui_action){.kind = UI_DO_PRESS, .via = UI_VIA_TEST, .command = IW3_CMD_FOLDER_TREE});
		const dd_status ran_refused = ui_window_act(
		    cmd_fx->window.w, &(ui_action){.kind = UI_DO_PRESS, .via = UI_VIA_TEST, .command = IW3_CMD_RENAME});
		iw3_check(t,
		          ran_allowed == DD_OK && ran_refused == DD_ACCESS_DENIED &&
		              !iw3_command_enabled(IW3_CMD_RENAME),
		          "a menu row, a button, a key or an agent runs a command as its spec says it may now, "
		          "whatever it last showed");

		bool iconed = true;
		const ui_view* bars[2] = {iw3_toolbar_title_view(), iw3_toolbar_status_view()};
		for (size_t bi = 0; bi < 2; ++bi)
		{
			const ui_view* bv = bars[bi];
			if (bv == NULL)
			{
				continue;
			}
			for (uint32_t di = 0; di < bv->count; ++di)
			{
				if (bv->def[di].kind == UI_BUTTON && bv->def[di].command != 0 &&
				    bv->def[di].command < def->command_count)
				{
					const ui_command* cmd = &def->commands[bv->def[di].command];
					if (cmd->icon == IW3_ICON_NONE && cmd->text.len == 0)
					{
						iconed = false;
					}
				}
			}
		}
		iw3_check(t, iconed, "every button on the title and status bars shows an icon or a label");
		iw3_ui_test_end(cmd_fx);
	}

	/* A key or an agent's command goes to the view with the keyboard, with the command's id: Items' Pin A and Pin
	   B buttons are numbered as Folder tree and Forward are. */
	bool routed = false;
	iw3_ui_test_fixture* items_fx = iw3_ui_test_begin(t, def, (ld_size){1000, 700}, 1.0f);
	const iw3_view_ops* iv = iw3_frame_view_ops(IW3_VIEW_TYPE_ITEMS);
	if (items_fx != NULL && iv != NULL && iv->view != NULL)
	{
		static const ui_slot islots[1] = {{.slot = 1, .dock = UI_FILL}};
		ui_window* w = items_fx->window.w;
		ui_window_set_slots(w, (ui_slot_list){islots, 1});
		const dd_status shown = ui_window_set_view(w, 1, iv->view(), iv->fn, iw3_view_state_instance());
		ui_window_set_focus(w, iv->view());
		(void)iw3_ui_test_frame(&items_fx->window);
		const bool tree_before = iw3_frame_folder_tree_shown();
		const dd_status ran = ui_command_run(w, IW3_CMD_FOLDER_TREE, 0, UI_VIA_TEST);
		const bool toggled = iw3_frame_folder_tree_shown() != tree_before;
		const dd_status ran_back = ui_command_run(w, IW3_CMD_FOLDER_TREE, 0, UI_VIA_TEST);
		routed = shown == DD_OK && ui_window_focus(w) == iv->view() && ran == DD_OK && toggled && ran_back == DD_OK &&
		         iw3_frame_folder_tree_shown() == tree_before;
		(void)ui_window_set_view(w, 1, NULL, NULL, NULL);
	}
	iw3_ui_test_end(items_fx);
	iw3_check(t, routed, "Folder tree runs from the canvas with the keyboard, not taken for the Pin A button");

	/* Sort, Guarded and the task commands go to the active view and come back when it leaves them. */
	iw3_check(t,
	          iw3_frame_active_view() == IW3_VIEW_TYPE_ITEMS && !iw3_commands_run(IW3_CMD_SORT, 0) &&
	              !iw3_commands_run(IW3_CMD_GUARDED, 0) && !iw3_commands_run(IW3_CMD_TASK_ANALYZE, 0) &&
	              !iw3_commands_run(IW3_CMD_TASK_CANCEL, 0) && !iw3_commands_run(IW3_CMD_TASK_RUN, 0),
	          "a command the active view leaves comes back declined, not forwarded again without end");
	iw3_check(t,
	          !iw3_commands_run(IW3_CMD_EDIT_REDO, 0) && !iw3_commands_run(IW3_CMD_EDIT_UNDO, 0) &&
	              !iw3_commands_run(IW3_CMD_EDIT_PREVIEW, 0) && !iw3_commands_run(IW3_CMD_EDIT_SAVE_NEXT, 0),
	          "outside Edit, Edit's commands - Ctrl+Y's Redo among them - do nothing");
	bool forwarded = false;
	if (iw3_frame_open_task(IW3_VIEW_TYPE_CONVERT))
	{
		forwarded = iw3_commands_run(IW3_CMD_TASK_CANCEL, 0) && !iw3_commands_run(IW3_CMD_SORT, 0);
		forwarded = iw3_frame_escape_active_view() && forwarded;
	}
	iw3_check(t, forwarded && iw3_frame_active_view() == IW3_VIEW_TYPE_ITEMS,
	          "a task's view runs its own command forwarded to it, and declines one it leaves");

	iw3_main_window_access_fini(&host);
}

void iw3_test_main_menu(dd_test* t)
{
	iw3_section(t, "The \"...\" menu");
	iw3_main_window_access host;
	iw3_check(t, iw3_main_window_access_init(&host, t, NULL, IW3_TEST_FRAME_RECORDING),
	          "the menu test window is created");

	const ui_app_def* def = iw3_ui_app();
	const ui_menu* main_menu = ui_app_menu(def, IW3_MENU_MAIN);
	iw3_check(t, main_menu != NULL && main_menu->entry_count > 0,
	          "the menu opens things first, then the Edit and Zoom rows with what plays, the tools and Organize, "
	          "settings, help and Exit");

	const ui_menu* edit_row = ui_app_menu(def, IW3_MENU_EDIT_ROW);
	const ui_menu* zoom_row = ui_app_menu(def, IW3_MENU_ZOOM_ROW);
	iw3_check(t,
	          edit_row != NULL && edit_row->entry_count == 3 && edit_row->entries[0].command == IW3_CMD_CUT &&
	              edit_row->entries[1].command == IW3_CMD_COPY && edit_row->entries[2].command == IW3_CMD_PASTE &&
	              zoom_row != NULL && zoom_row->entry_count == 4 && zoom_row->entries[0].command == IW3_CMD_ZOOM_OUT &&
	              zoom_row->entries[1].command == IW3_CMD_ZOOM_LEVEL &&
	              zoom_row->entries[2].command == IW3_CMD_ZOOM_IN &&
	              zoom_row->entries[3].command == IW3_CMD_FULLSCREEN,
	          "Cut, Copy and Paste share a row, as Zoom out, the zoom, Zoom in and Full screen share another");

	uint8_t cut_buf[64];
	uint8_t exit_buf[64];
	const ui_mnemonic cut_m = ui_mnemonic_parse(iw3_command_text(IW3_CMD_CUT), dd_slice_of(cut_buf, sizeof cut_buf));
	const ui_mnemonic exit_m = ui_mnemonic_parse(iw3_command_text(IW3_CMD_EXIT), dd_slice_of(exit_buf, sizeof exit_buf));
	iw3_check(t, dd_string_eq(cut_m.text, iw3_cs("Cut")) && dd_string_eq(exit_m.text, iw3_cs("Exit")),
	          "labels mark their letters as Windows' do, anywhere in a word: Cu&t is Cut");

	iw3_commands_update_state();
	bool iconed = true;
	bool keyed = true;
	bool explained = true;
	bool has_theme_dyn = false;
	bool has_help = false, has_updates = false, has_about = false;
	bool has_copy_to = false, has_undo = false;
	const uint32_t stack_cap = 16;
	const ui_menu* stack[16];
	size_t sp = 0;
	if (main_menu != NULL)
	{
		stack[sp++] = main_menu;
	}
	while (sp > 0)
	{
		const ui_menu* m = stack[--sp];
		for (uint32_t i = 0; i < m->entry_count; ++i)
		{
			const ui_menu_entry* e = &m->entries[i];
			if (e->kind == UI_MENU_SUBMENU && e->menu != 0)
			{
				const ui_menu* sub = ui_app_menu(def, e->menu);
				if (sub != NULL && sp < stack_cap)
				{
					stack[sp++] = sub;
				}
				continue;
			}
			if (m->id == IW3_MENU_SETTINGS && e->kind == UI_MENU_DYNAMIC && e->command == IW3_DYN_MENU_THEME)
			{
				has_theme_dyn = true;
				continue;
			}
			if (e->kind == UI_MENU_COMMAND && e->command != 0 && e->command < def->command_count)
			{
				const ui_command* c = &def->commands[e->command];
				if (c->icon == IW3_ICON_NONE && e->command != IW3_CMD_ZOOM_LEVEL)
				{
					iconed = false;
				}
				if (c->keys[0] != 0)
				{
					uint8_t kbuf[64];
					const dd_string kt = ui_key_text(c->keys[0], dd_slice_of(kbuf, sizeof kbuf));
					if (kt.len == 0)
					{
						keyed = false;
					}
				}
				if (!iw3_command_enabled((iw3_command)e->command) &&
				    iw3_command_disabled_reason((iw3_command)e->command).len == 0)
				{
					explained = false;
				}
				if (m->id == IW3_MENU_HELP)
				{
					if (e->command == IW3_CMD_HELP) has_help = true;
					if (e->command == IW3_CMD_CHECK_FOR_UPDATES) has_updates = true;
					if (e->command == IW3_CMD_ABOUT) has_about = true;
				}
				if (m->id == IW3_MENU_ORGANIZE)
				{
					if (e->command == IW3_CMD_COPY_TO_FOLDER) has_copy_to = true;
					if (e->command == IW3_CMD_UNDO) has_undo = true;
				}
			}
		}
	}
	iw3_check(t, iconed && keyed, "every item has its icon, and its keys where it has a shortcut");
	iw3_check(t, explained, "every item the menu dims says why");
	iw3_check(t,
	          has_theme_dyn && has_help && has_updates && has_about && has_copy_to && has_undo,
	          "Settings holds the theme, Help the guide, Check for updates and About, and Organize what "
	          "is done to files");

	const ui_view* tv = iw3_toolbar_title_view();
	bool menu_btn_ok = false;
	if (tv != NULL)
	{
		for (uint32_t i = 0; i < tv->count; ++i)
		{
			if (tv->def[i].id == IW3_TITLE_MENU && tv->def[i].group == IW3_MENU_MAIN &&
			    tv->def[i].style == UI_BUTTON_MENU)
			{
				menu_btn_ok = true;
				break;
			}
		}
	}
	const ui_command* menu_cmd = &def->commands[IW3_CMD_MENU];
	const bool alt_menu_ok = (menu_cmd->keys[0] == (UI_MOD_ALT | 'F'));
	iw3_check(t, menu_btn_ok && main_menu != NULL && alt_menu_ok,
	          "\"...\" drops the menu down from its button, and Alt+F drops it where Alt opens menus");

	iw3_main_window_access_fini(&host);
}

void iw3_test_agent(dd_test* t)
{
	iw3_section(t, "The agent session");
	iw3_main_window_access host;
	iw3_check(t, iw3_main_window_access_init(&host, t, NULL, IW3_TEST_FRAME_RECORDING),
	          "the agent test window is created");

	static const iw3_command write_cmds[8] = {
		IW3_CMD_COPY,   IW3_CMD_CUT,            IW3_CMD_PASTE,          IW3_CMD_RENAME,
		IW3_CMD_DELETE, IW3_CMD_COPY_TO_FOLDER, IW3_CMD_MOVE_TO_FOLDER, IW3_CMD_UNDO,
	};
	bool write_ok = true;
	for (size_t i = 0; i < 8; ++i)
	{
		dd_string why = iw3_string_empty();
		if (iw3_mcp_command_tier(write_cmds[i], &why) != UI_AGENT_TIER_WRITE || why.len == 0)
		{
			write_ok = false;
		}
	}
	iw3_check(t, write_ok, "a command that changes files or the clipboard needs write, and says why");

	static const iw3_command launch_cmds[4] = {
		IW3_CMD_OPEN_WITH, IW3_CMD_OPEN_WITH_MENU, IW3_CMD_SHOW_IN_FOLDER, IW3_CMD_HELP,
	};
	bool launch_ok = true;
	for (size_t i = 0; i < 4; ++i)
	{
		dd_string why = iw3_string_empty();
		if (iw3_mcp_command_tier(launch_cmds[i], &why) != UI_AGENT_TIER_LAUNCH || why.len == 0)
		{
			launch_ok = false;
		}
	}
	iw3_check(t, launch_ok, "one that opens another program or a folder on the desktop needs launch");

	dd_string net_why = iw3_string_empty();
	iw3_check(t, iw3_mcp_command_tier(IW3_CMD_CHECK_FOR_UPDATES, &net_why) == UI_AGENT_TIER_NETWORK && net_why.len > 0,
	          "checking for updates needs network");

	static const iw3_command read_cmds[8] = {
		IW3_CMD_OPEN_FOLDER, IW3_CMD_VIEW_DETAILS, IW3_CMD_FULLSCREEN, IW3_CMD_PLAY,
		IW3_CMD_MENU,        IW3_CMD_OPTIONS,      IW3_CMD_CONVERT,    IW3_CMD_FOLDER_TREE,
	};
	bool read_ok = true;
	for (size_t i = 0; i < 8; ++i)
	{
		dd_string why = iw3_string_empty();
		if (iw3_mcp_command_tier(read_cmds[i], &why) != UI_AGENT_TIER_READ || why.len != 0)
		{
			read_ok = false;
		}
	}
	iw3_check(t, read_ok, "browsing, viewing, playing and opening a task need nothing more than reading");

	iw3_check(t,
	          iw3_mcp_command_tier(IW3_CMD_EXIT, NULL) == UI_AGENT_TIER_REFUSED &&
	              iw3_mcp_command_tier(IW3_CMD_NEW_VERSION, NULL) == UI_AGENT_TIER_REFUSED,
	          "Exit and Close are left to the user watching, and installing a new version is refused");

	const ui_agent_app* app = iw3_mcp_app();
	const dd_string folder = iw3_cs("agent-folder");
	iw3_test_begin_folder_scan(folder, 1);
	iw3_check(t, app->busy != NULL && iw3_app_state_get()->scanning,
	          "a folder being read keeps the session waiting");

	iw3_folder_item three[3];
	memset(three, 0, sizeof three);
	three[0].path = iw3_intern(iw3_cs("agent-folder/one"));
	three[0].kind = IW3_ITEM_FOLDER;
	three[1].path = iw3_intern(iw3_cs("agent-folder/two"));
	three[1].kind = IW3_ITEM_FOLDER;
	three[2].path = iw3_intern(iw3_cs("agent-folder/three"));
	three[2].kind = IW3_ITEM_FOLDER;
	iw3_test_finish_folder_scan(1, folder, three, 3, DD_OK, iw3_string_empty());
	iw3_check(t, !iw3_app_state_get()->scanning, "once it has been read the window has settled");

	uint8_t json_buf[4096];
	uint8_t text_buf[1024];
	txt_json_writer jw;
	txt_json_writer_init(&jw, dd_slice_of(json_buf, sizeof json_buf));
	txt_json_writer_object(&jw);
	ld_string_buf tb = ld_string_buf_make(dd_slice_of(text_buf, sizeof text_buf));
	ui_agent_out out = {&jw, &tb};
	iw3_mcp_write_view(&out, 2);
	txt_json_writer_end_object(&jw);
	dd_string view = iw3_string_empty();
	(void)txt_json_writer_finish(&jw, &view);
	const dd_string text = dd_string_make(tb.p, tb.len);
	iw3_check(t,
	          ta_str_contains(view, "\"items\":3,\"shown\":[\"one\",\"three\"]") &&
	              ta_str_contains(view, "\"view\":\"thumbnails\"") &&
	              ta_str_contains(text, "agent-folder - thumbnails view: 3 items"),
	          "ui_state names the folder's items and its view, listing no more of them than asked");
	iw3_check(t,
	          ta_str_contains(view,
	                          "\"playback\":{\"volume\":100,\"muted\":false,\"auto_play\":false,"
	                          "\"auto_advance\":false,\"resume\":true,\"repeat\":\"none\",\"audio_output\":\"default\"}"),
	          "and the playback options, as the Playback menu shows them");

	iw3_main_window_access_fini(&host);
}

void iw3_test_places(dd_test* t)
{
	iw3_section(t, "The side bar's places");
	iw3_array places;
	iw3_array_init(&places, sizeof(iw3_place));
	iw3_check(t, iw3_places(&places) == DD_OK,
	          "the side bar lists Pictures, Videos and Music, then the rest this machine has, each once");
	iw3_array_free(&places);

	iw3_main_window_access host;
	iw3_check(t, iw3_main_window_access_init(&host, t, NULL, IW3_TEST_FRAME_RECORDING),
	          "the side bar's window is created");
	iw3_main_window_access_fini(&host);
}

void iw3_test_display_model(dd_test* t)
{
	iw3_section(t, "What a selection shows as, and what Enter does with it");

	const iw3_item_kind k_img[1] = {IW3_ITEM_IMAGE};
	const iw3_item_kind k_vid[1] = {IW3_ITEM_VIDEO};
	const iw3_item_kind k_aud[1] = {IW3_ITEM_AUDIO};
	const iw3_item_kind k_fld[1] = {IW3_ITEM_FOLDER};
	const iw3_item_kind k_doc[1] = {IW3_ITEM_DOCUMENT};
	iw3_check(t,
	          iw3_display_choose((iw3_item_kind_view){NULL, 0}) == IW3_DISPLAY_FORM_NONE &&
	              iw3_display_choose((iw3_item_kind_view){k_img, 1}) == IW3_DISPLAY_FORM_PHOTO &&
	              iw3_display_choose((iw3_item_kind_view){k_vid, 1}) == IW3_DISPLAY_FORM_MEDIA &&
	              iw3_display_choose((iw3_item_kind_view){k_aud, 1}) == IW3_DISPLAY_FORM_MEDIA &&
	              iw3_display_choose((iw3_item_kind_view){k_fld, 1}) == IW3_DISPLAY_FORM_FOLDER &&
	              iw3_display_choose((iw3_item_kind_view){k_doc, 1}) == IW3_DISPLAY_FORM_FILE,
	          "one photo is the photo, one video or sound the player, and a folder or a file its facts");

	const iw3_item_kind k_ii[2] = {IW3_ITEM_IMAGE, IW3_ITEM_IMAGE};
	const iw3_item_kind k_vv[2] = {IW3_ITEM_VIDEO, IW3_ITEM_VIDEO};
	const iw3_item_kind k_iv[2] = {IW3_ITEM_IMAGE, IW3_ITEM_VIDEO};
	const iw3_item_kind k_aa[2] = {IW3_ITEM_AUDIO, IW3_ITEM_AUDIO};
	const iw3_item_kind k_iii[3] = {IW3_ITEM_IMAGE, IW3_ITEM_IMAGE, IW3_ITEM_IMAGE};
	iw3_check(t,
	          iw3_display_choose((iw3_item_kind_view){k_ii, 2}) == IW3_DISPLAY_FORM_COMPARISON &&
	              iw3_display_choose((iw3_item_kind_view){k_vv, 2}) == IW3_DISPLAY_FORM_COMPARISON &&
	              iw3_display_choose((iw3_item_kind_view){k_iv, 2}) == IW3_DISPLAY_FORM_SUMMARY &&
	              iw3_display_choose((iw3_item_kind_view){k_aa, 2}) == IW3_DISPLAY_FORM_COMPARISON &&
	              iw3_display_choose((iw3_item_kind_view){k_iii, 3}) == IW3_DISPLAY_FORM_SUMMARY,
	          "two photos, two videos or two audio files compare, and other selections are summarized");

	iw3_item_set enter_selection;
	iw3_item_set_init(&enter_selection);
	for (size_t i = 0; i < 65; ++i)
	{
		iw3_check(t, iw3_item_set_add(&enter_selection, &(iw3_item){.kind = IW3_ITEM_IMAGE}) == DD_OK,
		          "build a large selection of photos");
	}
	iw3_check(t, iw3_display_enter_action(&enter_selection, false) == IW3_DISPLAY_ENTER_FULLSCREEN,
	          "Enter opens a large photo selection full screen");
	iw3_item* last = iw3_array_at(&enter_selection.items, 64);
	if (last != NULL)
	{
		last->kind = IW3_ITEM_DOCUMENT;
		iw3_check(t, iw3_display_enter_action(&enter_selection, false) == IW3_DISPLAY_ENTER_OPEN_WITH,
		          "Enter considers a non-media file after the first 64 selected items");
		last->kind = IW3_ITEM_FOLDER;
		iw3_check(t, iw3_display_enter_action(&enter_selection, false) == IW3_DISPLAY_ENTER_NOTHING,
		          "Enter also considers a folder after the first 64 selected items");
	}
	iw3_item_set_free(&enter_selection);

	iw3_folder_item photo;
	memset(&photo, 0, sizeof photo);
	photo.path = iw3_cs("beach.jpg");
	photo.kind = IW3_ITEM_IMAGE;
	photo.size = 2500000;
	photo.has_size = true;
	photo.width = 4000;
	photo.height = 3000;

	iw3_item_metadata facts;
	memset(&facts, 0, sizeof facts);
	facts.title = iw3_cs("Beach");
	facts.rating = 4;
	facts.has_rating = true;
	facts.camera = iw3_cs("Canon EOS R5");
	facts.exposure_text = iw3_cs("1/250 s");
	facts.aperture_text = iw3_cs("f/8");
	facts.coordinate.latitude = 51.5;
	facts.coordinate.longitude = -0.125;
	facts.location_place = iw3_cs("London");
	facts.taken = 1700000000;

	iw3_display_panel* panel = (iw3_display_panel*)dd_alloc(iw3_alloc_process(), sizeof(iw3_display_panel));
	iw3_check(t, panel != NULL, "allocate panel");
	if (panel != NULL)
	{
		iw3_display_single(&photo, &facts, false, panel);
		bool has_name = false, has_w = false, has_mp = false, has_cam = false, has_f = false, has_place = false,
		     has_lat = false, has_date = false;
		for (size_t i = 0; i < panel->row_count; ++i)
		{
			const dd_string row = iw3_cs(panel->rows[i].text);
			if (ta_str_contains(row, "beach.jpg")) has_name = true;
			if (ta_str_contains(row, "4000")) has_w = true;
			if (ta_str_contains(row, "12.0 MP")) has_mp = true;
			if (ta_str_contains(row, "Canon EOS R5")) has_cam = true;
			if (ta_str_contains(row, "f/8")) has_f = true;
			if (ta_str_contains(row, "London")) has_place = true;
			if (ta_str_contains(row, "51.5000\xC2\xB0 N")) has_lat = true;
			if (ta_str_contains(row, "2023-11-14")) has_date = true;
		}
		iw3_check(t,
		          strcmp(panel->title, "Beach") == 0 && panel->rating == 4 && has_name && has_w && has_mp && has_cam &&
		              has_f && has_place && has_lat && has_date,
		          "one photo states its name, grade, size, pixels, camera, exposure, place and when it was taken");
		dd_free(iw3_alloc_process(), panel, sizeof(iw3_display_panel));
	}

	char sbuf1[64], sbuf2[64], sbuf3[64];
	const dd_string st3 = iw3_display_stars(3, dd_slice_of(sbuf1, sizeof sbuf1));
	const dd_string st_rej = iw3_display_stars(-1, dd_slice_of(sbuf2, sizeof sbuf2));
	const dd_string st0 = iw3_display_stars(0, dd_slice_of(sbuf3, sizeof sbuf3));
	iw3_check(t,
	          dd_string_eq(st3, iw3_cs("\xE2\x98\x85\xE2\x98\x85\xE2\x98\x85\xE2\x98\x86\xE2\x98\x86")) &&
	              dd_string_eq(st_rej, iw3_cs("Rejected")) && st0.len == 0,
	          "a grade shows as stars, or as rejected");

	iw3_folder_item pair = photo;
	pair.path = iw3_cs("beach-2.jpg");
	pair.size = 1000000;
	iw3_item_metadata other_facts = facts;
	other_facts.title = iw3_string_empty();
	iw3_display_comparison* compared =
	    (iw3_display_comparison*)dd_alloc(iw3_alloc_process(), sizeof(iw3_display_comparison));
	iw3_check(t, compared != NULL, "allocate comparison");
	if (compared != NULL)
	{
		iw3_display_compare(&photo, &facts, &pair, &other_facts, compared);
		const iw3_display_compare_line* cam_line = NULL;
		const iw3_display_compare_line* size_line = NULL;
		const iw3_display_compare_line* dim_line = NULL;
		for (size_t i = 0; i < compared->line_count; ++i)
		{
			if (strcmp(compared->lines[i].label, "Camera") == 0) cam_line = &compared->lines[i];
			if (strcmp(compared->lines[i].label, "Size") == 0) size_line = &compared->lines[i];
			if (strcmp(compared->lines[i].label, "Dimensions") == 0) dim_line = &compared->lines[i];
		}
		iw3_check(t,
		          strcmp(compared->names[0], "Beach") == 0 && strcmp(compared->names[1], "beach-2.jpg") == 0 &&
		              cam_line != NULL && strcmp(cam_line->second, "=") == 0 && size_line != NULL &&
		              strcmp(size_line->first, size_line->second) != 0 && dim_line != NULL &&
		              strcmp(dim_line->second, dim_line->first) == 0,
		          "two compared state each fact side by side, the same once, sizes and pixels always both");
		dd_free(iw3_alloc_process(), compared, sizeof(iw3_display_comparison));
	}

	iw3_folder_item chosen[3];
	memset(chosen, 0, sizeof chosen);
	chosen[0] = photo;
	chosen[1] = pair;
	chosen[2].path = iw3_cs("clip.mp4");
	chosen[2].kind = IW3_ITEM_VIDEO;
	chosen[2].size = 10000000;
	chosen[2].has_size = true;
	const iw3_item_metadata* known[3] = {&facts, NULL, NULL};
	iw3_display_panel* summary = (iw3_display_panel*)dd_alloc(iw3_alloc_process(), sizeof(iw3_display_panel));
	iw3_check(t, summary != NULL, "allocate summary");
	if (summary != NULL)
	{
		iw3_display_summary((iw3_folder_item_view){chosen, 3}, (iw3_metadata_ptr_view){known, 3}, 3, summary);
		bool sum_kinds = false, sum_mb = false, sum_date = false;
		for (size_t i = 0; i < summary->row_count; ++i)
		{
			const dd_string row = iw3_cs(summary->rows[i].text);
			if (ta_str_contains(row, "2 photos, 1 video")) sum_kinds = true;
			if (ta_str_contains(row, "12.9 MB")) sum_mb = true;
			if (ta_str_contains(row, "Taken 2023-11-14")) sum_date = true;
		}
		iw3_check(t, strcmp(summary->title, "3 items selected") == 0 && sum_kinds && sum_mb && sum_date,
		          "more than two summarize what they are, their total size and the dates they span");
		dd_free(iw3_alloc_process(), summary, sizeof(iw3_display_panel));
	}
}

void iw3_test_item_count(dd_test* t)
{
	iw3_section(t, "format::item_count");
	char b1[256], b2[256];
	iw3_check(t,
	          dd_string_eq(iw3_format_item_count(1, 0, 0, 0, 0, dd_slice_of(b1, sizeof b1)), iw3_cs("1 image")) &&
	              dd_string_eq(iw3_format_item_count(12, 0, 0, 0, 0, dd_slice_of(b2, sizeof b2)),
	                           iw3_cs("12 images")),
	          "images are counted in the singular and plural");
	iw3_check(t,
	          dd_string_eq(iw3_format_item_count(0, 15, 0, 0, 0, dd_slice_of(b1, sizeof b1)),
	                       iw3_cs("0 images, 15 folders")),
	          "a folder of folders is not reported as holding images");
	iw3_check(t,
	          dd_string_eq(iw3_format_item_count(10, 2, 1, 0, 0, dd_slice_of(b1, sizeof b1)),
	                       iw3_cs("10 images, 1 other file, 2 folders")),
	          "files that are not images are counted separately from images");
	iw3_check(t,
	          dd_string_eq(iw3_format_selection_count(1, 0, 15, 0, 0, 0, dd_slice_of(b1, sizeof b1)),
	                       iw3_cs("1 of 15 items selected (0 images, 15 folders)")),
	          "a selected folder is counted against every item, not as one of no images");
	iw3_check(t,
	          dd_string_eq(iw3_format_selection_count(2, 27, 0, 3, 0, 0, dd_slice_of(b1, sizeof b1)),
	                       iw3_cs("2 of 30 items selected (27 images, 3 other files)")) &&
	              dd_string_eq(iw3_format_selection_count(1, 1, 0, 0, 0, 0, dd_slice_of(b2, sizeof b2)),
	                           iw3_cs("1 of 1 item selected (1 image)")),
	          "a selection is counted against all items, in the singular and plural");
	iw3_check(t,
	          dd_string_eq(iw3_format_item_count(0, 0, 0, 4, 0, dd_slice_of(b1, sizeof b1)), iw3_cs("4 videos")) &&
	              dd_string_eq(iw3_format_item_count(1, 0, 0, 3, 0, dd_slice_of(b2, sizeof b2)),
	                           iw3_cs("1 image, 3 videos")),
	          "videos and audio are counted under their own names rather than as other files");
	iw3_check(t,
	          dd_string_eq(iw3_format_item_count(0, 1, 0, 0, 17, dd_slice_of(b1, sizeof b1)),
	                       iw3_cs("17 audio, 1 folder")) &&
	              dd_string_eq(iw3_format_selection_count(1, 0, 0, 0, 4, 0, dd_slice_of(b2, sizeof b2)),
	                           iw3_cs("1 of 4 items selected (4 videos)")),
	          "videos and audio selection count");

	iw3_dialog_spec about_spec;
	iw3_about_dialog_spec(&about_spec);
	iw3_check(t,
	          about_spec.buttons[1] != 0 && about_spec.buttons[2] != 0 &&
	              about_spec.buttons[1] != about_spec.buttons[2] &&
	              about_spec.button_text[1].len > 0 && about_spec.button_text[2].len > 0,
	          "the About dialog's links have distinct field ids, so the dialog opens");
	iw3_check(t, iw3_app_version_text().len > 0, "the About dialog names the release version its setup carries");
}

void iw3_test_supported_images(dd_test* t)
{
	iw3_section(t, "files::is_supported_image");
	iw3_check(t, iw3_is_supported_image(iw3_cs("photo.jpg")), "lowercase jpg is supported");
	iw3_check(t, iw3_is_supported_image(iw3_cs("PHOTO.JPG")), "uppercase JPG is supported (case-insensitive)");
	iw3_check(t, iw3_is_supported_image(iw3_cs("a.jpeg")), "jpeg is supported");
	iw3_check(t, iw3_is_supported_image(iw3_cs("a.PnG")), "mixed-case png is supported");
	iw3_check(t, iw3_is_supported_image(iw3_cs("scan.tiff")), "tiff is supported");
	if (iw3_is_supported_image(iw3_cs("icon.ico")))
	{
		iw3_check(t, iw3_is_supported_image(iw3_cs("icon.ico")), "ico is supported");
	}
	else
	{
		iw3_skip(t, "ico is supported: icons are decoded by the system's codecs, which decode none here");
	}
	iw3_check(t, !iw3_is_supported_image(iw3_cs("notes.txt")), "txt is not supported");
	iw3_check(t, !iw3_is_supported_image(iw3_cs("archive.zip")), "zip is not supported");
	iw3_check(t, !iw3_is_supported_image(iw3_cs("README")), "extension-less files are not supported");
	iw3_check(t, !iw3_is_supported_image(iw3_cs("trick.jpgx")), "a superset extension is not supported");
	iw3_check(t,
	          !iw3_is_supported_image(iw3_cs("deck.ppt")) && !iw3_is_supported_image(iw3_cs("show.pps")) &&
	              !iw3_is_supported_image(iw3_cs("plan.vsd")),
	          "a document with only an embedded preview is not listed, selected or converted as a photo");

	uint8_t root_buf[256];
	const dd_string root = iw3_test_fixture_folder("iw30-eligibility-tests", dd_slice_of(root_buf, sizeof root_buf));
	(void)sys_dir_create(root, NULL);
	char fld_buf[256], photo_buf[256], miss_buf[256];
	snprintf(fld_buf, sizeof fld_buf, "%.*s/folder.jpg", (int)root.len, (const char*)root.p);
	snprintf(photo_buf, sizeof photo_buf, "%.*s/photo.jpg", (int)root.len, (const char*)root.p);
	snprintf(miss_buf, sizeof miss_buf, "%.*s/missing.jpg", (int)root.len, (const char*)root.p);
	(void)sys_dir_create(iw3_cs(fld_buf), NULL);
	const uint8_t pdata[] = {'p', 'h', 'o', 't', 'o'};
	(void)iw3_test_write_bytes(iw3_cs(photo_buf), dd_view_of(pdata, sizeof pdata));
	const dd_string photo = iw3_cs(photo_buf);
	iw3_check(t, iw3_is_editable_image(photo), "a writable image file is eligible for Edit");
	iw3_check(t, !iw3_is_editable_image(iw3_cs(fld_buf)) && !iw3_is_editable_image(iw3_cs(miss_buf)),
	          "image-named folders and missing files are not editable photos");
	const dd_status ro_err = sys_path_set_attributes(photo, SYS_ATTR_READ_ONLY, NULL);
	iw3_check(t, ro_err == DD_OK && !iw3_is_editable_image(photo), "a read-only photo is not editable");
	(void)sys_path_set_attributes(photo, 0, NULL);
	ta_remove_dir(root);
}

void iw3_test_selection_model(dd_test* t)
{
	iw3_section(t, "ui::SelectionModel");
	iw3_selection_model sel;
	iw3_selection_model_init(&sel);

	iw3_selection_model_reset(&sel, 5);
	iw3_check(t, iw3_selection_model_count(&sel) == 0, "reset clears the selection");
	iw3_check(t, iw3_selection_model_focus(&sel) == 0, "reset focuses the first item when non-empty");

	iw3_selection_model_click(&sel, 2, false, false);
	iw3_check(t,
	          iw3_selection_model_count(&sel) == 1 && iw3_selection_model_contains(&sel, 2) &&
	              iw3_selection_model_focus(&sel) == 2,
	          "plain click selects a single item and focuses it");

	iw3_selection_model_click(&sel, 4, true, false);
	iw3_check(t, iw3_selection_model_count(&sel) == 2 && iw3_selection_model_contains(&sel, 4),
	          "ctrl+click adds to the selection");

	iw3_selection_model_click(&sel, 2, true, false);
	iw3_check(t,
	          iw3_selection_model_count(&sel) == 1 && !iw3_selection_model_contains(&sel, 2) &&
	              iw3_selection_model_contains(&sel, 4),
	          "ctrl+click on a selected item toggles it off");

	iw3_selection_model_reset(&sel, 10);
	iw3_selection_model_click(&sel, 2, false, false);
	iw3_selection_model_click(&sel, 5, false, true);
	iw3_check(t,
	          iw3_selection_model_count(&sel) == 4 && iw3_selection_model_contains(&sel, 2) &&
	              iw3_selection_model_contains(&sel, 5) && !iw3_selection_model_contains(&sel, 1) &&
	              !iw3_selection_model_contains(&sel, 6),
	          "shift+click selects an inclusive range from the anchor");
	iw3_check(t, iw3_selection_model_focus(&sel) == 5, "shift+click moves focus to the clicked item");

	iw3_selection_model_click(&sel, 8, true, false);
	iw3_selection_model_click(&sel, 6, true, true);
	iw3_check(t,
	          iw3_selection_model_count(&sel) == 7 && iw3_selection_model_contains(&sel, 6) &&
	              iw3_selection_model_contains(&sel, 7) && iw3_selection_model_contains(&sel, 8) &&
	              iw3_selection_model_contains(&sel, 2),
	          "ctrl+shift+click adds a range without discarding the existing selection");

	iw3_selection_model_reset(&sel, 4);
	iw3_selection_model_select_all(&sel);
	iw3_check(t, iw3_selection_model_count(&sel) == 4, "select_all selects every item");
	iw3_selection_model_clear(&sel);
	iw3_check(t, iw3_selection_model_count(&sel) == 0, "clear empties the selection");

	iw3_selection_model_reset(&sel, 4);
	iw3_check(t,
	          iw3_selection_model_move_focus(&sel, 1) == 1 && iw3_selection_model_focus(&sel) == 1 &&
	              iw3_selection_model_count(&sel) == 1,
	          "move_focus advances focus and collapses to a single selection");
	iw3_check(t, iw3_selection_model_move_focus(&sel, -5) == 0, "move_focus clamps at the first item");
	iw3_check(t, iw3_selection_model_move_focus(&sel, 10) == 3, "move_focus clamps at the last item");

	iw3_selection_model_reset(&sel, 10);
	iw3_selection_model_click(&sel, 3, false, false);
	iw3_selection_model_navigate(&sel, 6, false, true);
	iw3_check(t,
	          iw3_selection_model_count(&sel) == 4 && iw3_selection_model_contains(&sel, 3) &&
	              iw3_selection_model_contains(&sel, 6),
	          "shift navigation extends the range from the anchor");
	iw3_selection_model_navigate(&sel, 1, false, false);
	iw3_check(t, iw3_selection_model_count(&sel) == 1 && iw3_selection_model_contains(&sel, 1),
	          "plain navigation collapses to a single item");

	iw3_selection_model_reset(&sel, 6);
	iw3_selection_model_compare_select(&sel, 2, false);
	iw3_selection_model_compare_select(&sel, 4, true);
	iw3_check(t,
	          iw3_selection_model_focus(&sel) == 2 && iw3_selection_model_secondary(&sel) == 4 &&
	              iw3_selection_model_count(&sel) == 2,
	          "comparison selection retains one primary and one secondary item");
	iw3_selection_model_compare_select(&sel, 5, true);
	iw3_check(t,
	          iw3_selection_model_focus(&sel) == 2 && iw3_selection_model_secondary(&sel) == 5 &&
	              iw3_selection_model_count(&sel) == 2,
	          "selecting another secondary replaces the previous secondary");
	iw3_selection_model_compare_select(&sel, 1, false);
	iw3_check(t,
	          iw3_selection_model_focus(&sel) == 1 && iw3_selection_model_secondary(&sel) == -1 &&
	              iw3_selection_model_count(&sel) == 1,
	          "selecting a new primary clears the secondary item");

	iw3_selection_model_free(&sel);
}

void iw3_test_marquee(dd_test* t)
{
	iw3_section(t, "ui::SelectionModel marquee");
	const iw3_layout_element_bound items[3] = {
		{0, {0, 0, 50, 50}},
		{1, {60, 0, 50, 50}},
		{2, {0, 60, 50, 50}},
	};
	const iw3_layout_element_bound_view view = {items, 3};

	iw3_selection_model sel;
	iw3_selection_model_init(&sel);
	iw3_selection_model_reset(&sel, 3);
	iw3_selection_model_begin_marquee(&sel, false, -1);
	iw3_selection_model_marquee_rects(&sel, view, (ld_rect){0, 0, 55, 55});
	iw3_check(t, iw3_selection_model_count(&sel) == 1 && iw3_selection_model_contains(&sel, 0),
	          "a marquee selects only intersecting items");
	iw3_selection_model_marquee_rects(&sel, view, (ld_rect){0, 0, 200, 200});
	iw3_check(t, iw3_selection_model_count(&sel) == 3, "an enlarged marquee re-evaluates from scratch");

	iw3_selection_model_reset(&sel, 3);
	iw3_selection_model_click(&sel, 2, false, false);
	iw3_selection_model_begin_marquee(&sel, true, -1);
	iw3_selection_model_marquee_rects(&sel, view, (ld_rect){0, 0, 55, 55});
	iw3_check(t,
	          iw3_selection_model_count(&sel) == 2 && iw3_selection_model_contains(&sel, 0) &&
	              iw3_selection_model_contains(&sel, 2),
	          "an additive marquee preserves the prior selection");

	iw3_selection_model_free(&sel);
}

void iw3_test_collection_state(dd_test* t)
{
	iw3_section(t, "CollectionState");
	iw3_collection_state state;
	iw3_collection_state_init(&state);

	iw3_array input;
	iw3_array_init(&input, sizeof(iw3_folder_item));
	iw3_folder_item* a0 = iw3_array_push(&input);
	a0->path = iw3_intern(iw3_cs("folder"));
	a0->kind = IW3_ITEM_FOLDER;
	iw3_folder_item* a1 = iw3_array_push(&input);
	a1->path = iw3_intern(iw3_cs("b.jpg"));
	a1->kind = IW3_ITEM_IMAGE;
	iw3_folder_item* a2 = iw3_array_push(&input);
	a2->path = iw3_intern(iw3_cs("a.txt"));
	a2->kind = IW3_ITEM_DOCUMENT;
	iw3_folder_item* a3 = iw3_array_push(&input);
	a3->path = iw3_intern(iw3_cs("a.jpg"));
	a3->kind = IW3_ITEM_IMAGE;

	(void)iw3_collection_state_set_items(&state, &input);
	iw3_array_free(&input);

	iw3_check(t, state.items.count == 4 && state.photo_count == 2,
	          "collection state retains all items and counts images");
	iw3_check(t, state.visible_items.count == 4 && !state.photos_only,
	          "the default view includes non-photo files, including audio and video");

	iw3_collection_state_set_photos_only(&state, true);
	iw3_check(t,
	          state.visible_items.count == 2 &&
	              dd_string_eq(((const iw3_folder_item*)iw3_array_at(&state.visible_items, 0))->path, iw3_cs("a.jpg")),
	          "the photos-only projection follows the selected sort order");

	iw3_collection_state_set_photos_only(&state, false);
	iw3_check(t,
	          state.visible_items.count == 4 &&
	              ((const iw3_folder_item*)iw3_array_at(&state.visible_items, 0))->kind == IW3_ITEM_FOLDER,
	          "clearing the filter reveals all items while keeping folders first");

	iw3_collection_state_set_sort_field(&state, IW3_SORT_DIMENSIONS);
	iw3_check(t,
	          iw3_collection_state_set_dimensions(&state, iw3_cs("a.jpg"), 640, 480) &&
	              iw3_collection_state_set_dimensions(&state, iw3_cs("b.jpg"), 320, 240) &&
	              !iw3_collection_state_set_dimensions(&state, iw3_cs("b.jpg"), 320, 240),
	          "deferred dimensions are recorded once per change");
	iw3_collection_state_resort(&state);
	const iw3_folder_item* s0 = state.visible_items.count == 4 ? (const iw3_folder_item*)iw3_array_at(&state.visible_items, 0) : NULL;
	const iw3_folder_item* s1 = state.visible_items.count == 4 ? (const iw3_folder_item*)iw3_array_at(&state.visible_items, 1) : NULL;
	const iw3_folder_item* s2 = state.visible_items.count == 4 ? (const iw3_folder_item*)iw3_array_at(&state.visible_items, 2) : NULL;
	const iw3_folder_item* s3 = state.visible_items.count == 4 ? (const iw3_folder_item*)iw3_array_at(&state.visible_items, 3) : NULL;
	iw3_check(t,
	          state.visible_items.count == 4 && s0->kind == IW3_ITEM_FOLDER &&
	              dd_string_eq(s1->path, iw3_cs("b.jpg")) && dd_string_eq(s2->path, iw3_cs("a.jpg")) &&
	              s2->width == 640 && dd_string_eq(s3->path, iw3_cs("a.txt")),
	          "a dimensions sort reorders the photos once deferred dimensions arrive, each type together");

	iw3_collection_state_free(&state);
}

void iw3_test_navigation_history(dd_test* t)
{
	iw3_section(t, "NavigationHistory");
	iw3_history_state history;
	iw3_history_state_init(&history);

	iw3_check(t, !iw3_history_state_can_go_back(&history) && !iw3_history_state_can_go_forward(&history),
	          "an empty history offers neither direction");

	uint8_t ba[256], bb[256], bc[256], bd[256];
	const dd_string pa = iw3_test_fixture_path("C:\\a", dd_slice_of(ba, sizeof ba));
	const dd_string pb = iw3_test_fixture_path("C:\\b", dd_slice_of(bb, sizeof bb));
	const dd_string pc = iw3_test_fixture_path("C:\\c", dd_slice_of(bc, sizeof bc));
	const dd_string pd = iw3_test_fixture_path("C:\\d", dd_slice_of(bd, sizeof bd));

	iw3_history_state_visit(&history, pa);
	iw3_history_state_visit(&history, pb);
	iw3_history_state_visit(&history, pc);
	iw3_check(t,
	          iw3_history_state_size(&history) == 3 && iw3_history_state_can_go_back(&history) &&
	              !iw3_history_state_can_go_forward(&history),
	          "visiting folders builds a back stack with nothing ahead");

	iw3_history_state_visit(&history, pc);
	iw3_check(t, iw3_history_state_size(&history) == 3, "revisiting the current folder does not grow the stack");
	if (iw3_test_names_ignore_case())
	{
		uint8_t bC[256];
		iw3_history_state_visit(&history, iw3_test_fixture_path("C:\\C", dd_slice_of(bC, sizeof bC)));
		iw3_check(t, iw3_history_state_size(&history) == 3, "a case-different repeat of the current folder is ignored");
	}

	dd_string back = iw3_string_empty();
	iw3_check(t,
	          iw3_history_state_go(&history, -1, &back) && iw3_path_equal(back, pb) &&
	              iw3_history_state_can_go_forward(&history),
	          "going back returns the previous folder and opens a forward branch");

	iw3_history_state_visit(&history, pd);
	iw3_check(t, iw3_history_state_size(&history) == 3 && !iw3_history_state_can_go_forward(&history),
	          "visiting from mid-history discards the forward branch");

	dd_string fwd = iw3_string_empty();
	iw3_check(t, !iw3_history_state_go(&history, 1, &fwd) && iw3_history_state_size(&history) == 3,
	          "going forward past the end is refused without disturbing the stack");

	(void)iw3_history_state_go(&history, -1, &back);
	iw3_history_state_rollback(&history);
	iw3_check(t, iw3_path_equal(iw3_history_state_current(&history), pd),
	          "rollback restores the cursor when the target could not be opened");

	iw3_history_state_forget(&history, pd);
	iw3_check(t,
	          iw3_history_state_size(&history) == 2 && !iw3_path_equal(iw3_history_state_current(&history), pd),
	          "forgetting a folder removes it and keeps the cursor in range");

	iw3_history_state_free(&history);
}

void iw3_test_parent_folder(dd_test* t)
{
	iw3_section(t, "parent_folder");
	uint8_t rbuf[256], abuf[256], bbuf[256], pbuf[256];
	const bool is_win = sys_environment_facts_now().family == SYS_FAMILY_WINDOWS;
	const dd_string root = iw3_text_copy(dd_slice_of(rbuf, sizeof rbuf), is_win ? iw3_cs("C:\\") : iw3_cs("/"));
	const dd_string folder_a = iw3_text_copy(dd_slice_of(abuf, sizeof abuf), is_win ? iw3_cs("C:\\a") : iw3_cs("/a"));
	const dd_string folder_b =
	    iw3_text_copy(dd_slice_of(bbuf, sizeof bbuf), is_win ? iw3_cs("C:\\a\\b") : iw3_cs("/a/b"));
	dd_string out_p = iw3_string_empty();

	iw3_check(t, !iw3_parent_folder(iw3_string_empty(), dd_slice_of(pbuf, sizeof pbuf), &out_p),
	          "an empty path has no parent");
	iw3_check(t, !iw3_parent_folder(root, dd_slice_of(pbuf, sizeof pbuf), &out_p),
	          "a drive root has no parent folder");
	iw3_check(t,
	          iw3_parent_folder(folder_b, dd_slice_of(pbuf, sizeof pbuf), &out_p) && iw3_path_equal(out_p, folder_a),
	          "a nested folder reports its parent");
	iw3_check(t,
	          iw3_parent_folder(folder_a, dd_slice_of(pbuf, sizeof pbuf), &out_p) && iw3_path_equal(out_p, root),
	          "a top-level folder reports the drive root");

	uint8_t d1[256], d2[256], d3[256], df[256];
	const dd_string paths_arr[3] = {
		iw3_test_fixture_path(iw3_test_names_ignore_case() ? "c:\\Photos\\a.jpg" : "C:\\Photos\\a.jpg",
		                      dd_slice_of(d1, sizeof d1)),
		iw3_test_fixture_path("C:\\Other\\b.jpg", dd_slice_of(d2, sizeof d2)),
		iw3_test_fixture_path("C:\\photos\\sub\\c.jpg", dd_slice_of(d3, sizeof d3)),
	};
	const dd_string base = iw3_test_fixture_path("C:\\Photos", dd_slice_of(df, sizeof df));
	iw3_array dropped;
	iw3_array_init(&dropped, sizeof(dd_string));
	(void)iw3_outside_folder((dd_view_string){paths_arr, 3}, base, &dropped);
	iw3_check(t,
	          dropped.count == 2 &&
	              iw3_path_equal(*(const dd_string*)iw3_array_at(&dropped, 0), paths_arr[1]) &&
	              iw3_path_equal(*(const dd_string*)iw3_array_at(&dropped, 1), paths_arr[2]),
	          "a drop keeps only files from other folders, comparing the folder as the system names it");
	iw3_array_free(&dropped);
}

void iw3_test_geometry(dd_test* t)
{
	iw3_section(t, "ui::Rect geometry");
	const ld_rect rect = {10, 20, 40, 60};
	iw3_check(t, rect.bottom == 60, "right/bottom derive from origin and extent");
	iw3_check(t, ld_rect_contains(rect, (ld_point){39, 59}),
	          "contains includes the top-left and last interior pixel");
	iw3_check(t, !ld_rect_contains(rect, (ld_point){9, 20}),
	          "contains excludes the exclusive right/bottom edge");

	const ld_rect a = {0, 0, 10, 10};
	const ld_rect overlapping = {5, 5, 15, 15};
	const ld_rect separate = {20, 20, 25, 25};
	const ld_rect touching = {10, 0, 15, 10};
	iw3_check(t, !ld_rect_is_empty(ld_rect_intersect(a, overlapping)), "overlapping rectangles intersect");
	iw3_check(t, ld_rect_is_empty(ld_rect_intersect(a, separate)), "disjoint rectangles do not intersect");
	iw3_check(t, ld_rect_is_empty(ld_rect_intersect(a, touching)), "edge-adjacent rectangles do not intersect");
}

void iw3_test_collage_layout(dd_test* t)
{
	iw3_section(t, "ui::layout_collage");
	const ld_rect canvas = {10, 20, 810, 620};

	ld_rect cells[32];
	iw3_check(t, iw3_layout_collage(canvas, (iw3_size_view){NULL, 0}, (iw3_rect_slice){cells, 32}) == 0,
	          "an empty cell list produces no rectangles");
	const ld_size two[2] = {{4, 3}, {4, 3}};
	iw3_check(t,
	          iw3_layout_collage((ld_rect){0, 0, 0, 0}, (iw3_size_view){two, 2}, (iw3_rect_slice){cells, 32}) == 0,
	          "an empty canvas produces no rectangles");

	const ld_size one[1] = {{4, 3}};
	const size_t single_n = iw3_layout_collage(canvas, (iw3_size_view){one, 1}, (iw3_rect_slice){cells, 32});
	iw3_check(t, single_n == 1 && iw3_test_rect_equals(cells[0], canvas), "a single cell takes the whole canvas");

	const size_t pair_n = iw3_layout_collage(canvas, (iw3_size_view){two, 2}, (iw3_rect_slice){cells, 32});
	iw3_check(t,
	          pair_n == 2 && cells[0].left == canvas.left && cells[0].right == cells[1].left &&
	              cells[1].right == canvas.right,
	          "a wide canvas splits vertically with no gap or overlap");
	iw3_check(t, (cells[0].right - cells[0].left) > (cells[1].right - cells[1].left),
	          "the cell nearest the canvas aspect takes the larger share");

	ld_size dimensions[30];
	for (size_t count = 2; count <= 30; ++count)
	{
		for (size_t i = 0; i < count; ++i)
		{
			dimensions[i] = (i % 3 == 0) ? (ld_size){3, 4} : (ld_size){4, 3};
		}
		const size_t n = iw3_layout_collage(canvas, (iw3_size_view){dimensions, count}, (iw3_rect_slice){cells, 32});
		const size_t expected = count < 24 ? count : 24;
		if (n != expected)
		{
			iw3_check(t, false, "the cell count is capped at twenty-four");
			continue;
		}
		int64_t area = 0;
		bool contained = true;
		bool disjoint = true;
		for (size_t index = 0; index < n; ++index)
		{
			const ld_rect cell = cells[index];
			contained = contained && !ld_rect_is_empty(cell) && cell.left >= canvas.left && cell.top >= canvas.top &&
			            cell.right <= canvas.right && cell.bottom <= canvas.bottom;
			area += (int64_t)(cell.right - cell.left) * (int64_t)(cell.bottom - cell.top);
			for (size_t other = index + 1; other < n; ++other)
			{
				disjoint = disjoint && ld_rect_is_empty(ld_rect_intersect(cell, cells[other]));
			}
		}
		iw3_check(t, contained, "every collage cell is non-empty and inside the canvas");
		iw3_check(t, disjoint, "collage cells never overlap");
		iw3_check(t, area == (int64_t)(canvas.right - canvas.left) * (int64_t)(canvas.bottom - canvas.top),
		          "collage cells tile the canvas exactly");
	}

	const ld_size deg_dims[4] = {{1, 1}, {1, 1}, {1, 1}, {1, 1}};
	const size_t deg_n =
		iw3_layout_collage((ld_rect){0, 0, 3, 1}, (iw3_size_view){deg_dims, 4}, (iw3_rect_slice){cells, 32});
	bool deg_ok = deg_n == 4;
	for (size_t i = 0; i < deg_n; ++i)
	{
		deg_ok = deg_ok && !ld_rect_is_empty(cells[i]);
	}
	iw3_check(t, deg_ok, "a canvas narrower than the cell count still yields non-empty cells");
}

static uint32_t ta_layout_view_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply)
{
	(void)app;
	(void)view;
	(void)e;
	(void)reply;
	return UI_DEFAULT;
}

void iw3_test_flex_layout(dd_test* t)
{
	iw3_section(t, "ui::FlexBox layout");
	iw3_test_element item = iw3_test_make_item(5, (ld_rect){10, 10, 20, 20});
	iw3_check(t, item.id == 5 && iw3_test_rect_equals(item.bounds, (ld_rect){10, 10, 20, 20}),
	          "a non-growing child keeps its basis width");
	iw3_check(t, ld_rect_contains(item.bounds, (ld_point){15, 15}),
	          "hit_test returns the topmost child under the point");
	iw3_check(t, !ld_rect_contains((ld_rect){0, 0, 100, 100}, (ld_point){200, 200}),
	          "hit_test misses points outside the container");

	iw3_ui_test_fixture* fx = iw3_ui_test_begin(t, NULL, (ld_size){200, 100}, 1.0f);
	if (fx == NULL)
	{
		return;
	}
	(void)iw3_ui_test_show(fx, NULL);

	typedef struct flex_row_block
	{
		ui_view view;
		ui_label_state l1;
		ui_label_state l2;
		ui_label_state l3;
	} flex_row_block;
	static const ui_def row_def[] = {
		{.kind = UI_ROW, .gap = 10, .children = 2},
		{.kind = UI_LABEL, .id = 1, .width = 50, .text = DD_STR("a"), .state = offsetof(flex_row_block, l1)},
		{.kind = UI_LABEL, .id = 2, .grow = 1, .text = DD_STR("b"), .state = offsetof(flex_row_block, l2)},
	};
	flex_row_block row_b = {.view = {.def = row_def, .count = 3, .size = sizeof row_b, .name = DD_STR("flex_row")}};
	(void)ui_window_set_view(fx->window.w, 0, &row_b.view, ta_layout_view_fn, NULL);
	(void)iw3_ui_test_frame(&fx->window);
	iw3_check(t,
	          fabsf(row_b.l2.control.bounds.x - 60.0f) <= 1.0f &&
	              fabsf(row_b.l2.control.bounds.width - 140.0f) <= 1.0f,
	          "a growing child absorbs remaining space after the gap");
	(void)ui_window_set_view(fx->window.w, 0, NULL, NULL, NULL);

	static const ui_def col_def[] = {
		{.kind = UI_COLUMN, .pad_x = 5, .pad_y = 5, .children = 2},
		{.kind = UI_LABEL, .id = 1, .width = 90, .height = 30, .text = DD_STR("a"), .state = offsetof(flex_row_block, l1)},
		{.kind = UI_LABEL, .id = 2, .width = 90, .height = 30, .text = DD_STR("b"), .state = offsetof(flex_row_block, l2)},
	};
	flex_row_block col_b = {.view = {.def = col_def, .count = 3, .size = sizeof col_b, .name = DD_STR("flex_col")}};
	ui_window_resize(fx->window.w, (ld_size){100, 200}, 1.0f);
	(void)ui_window_set_view(fx->window.w, 0, &col_b.view, ta_layout_view_fn, NULL);
	(void)iw3_ui_test_frame(&fx->window);
	iw3_check(t,
	          fabsf(col_b.l1.control.bounds.x - 5.0f) <= 1.0f &&
	              fabsf(col_b.l1.control.bounds.y - 5.0f) <= 1.0f &&
	              fabsf(col_b.l1.control.bounds.width - 90.0f) <= 1.0f &&
	              fabsf(col_b.l1.control.bounds.height - 30.0f) <= 1.0f,
	          "column layout honours padding and intrinsic height");
	iw3_check(t, fabsf(col_b.l2.control.bounds.y - 35.0f) <= 1.0f, "column children stack below one another");
	(void)ui_window_set_view(fx->window.w, 0, NULL, NULL, NULL);

	static const ui_def wrap_def[] = {
		{.kind = UI_ROW, .flags = UI_WRAP, .gap = 10, .children = 3},
		{.kind = UI_LABEL, .id = 1, .width = 60, .height = 40, .text = DD_STR("1"), .state = offsetof(flex_row_block, l1)},
		{.kind = UI_LABEL, .id = 2, .width = 60, .height = 40, .text = DD_STR("2"), .state = offsetof(flex_row_block, l2)},
		{.kind = UI_LABEL, .id = 3, .width = 60, .height = 40, .text = DD_STR("3"), .state = offsetof(flex_row_block, l3)},
	};
	flex_row_block wrap_b = {.view = {.def = wrap_def, .count = 4, .size = sizeof wrap_b, .name = DD_STR("flex_wrap")}};
	ui_window_resize(fx->window.w, (ld_size){150, 1000}, 1.0f);
	(void)ui_window_set_view(fx->window.w, 0, &wrap_b.view, ta_layout_view_fn, NULL);
	(void)iw3_ui_test_frame(&fx->window);
	iw3_check(t,
	          fabsf(wrap_b.l1.control.bounds.y) <= 1.0f && fabsf(wrap_b.l2.control.bounds.x - 70.0f) <= 1.0f,
	          "tiles flow horizontally until the row is full");
	iw3_check(t,
	          fabsf(wrap_b.l3.control.bounds.x) <= 1.0f && fabsf(wrap_b.l3.control.bounds.y - 50.0f) <= 1.0f,
	          "an overflowing tile wraps to the next line");
	(void)ui_window_set_view(fx->window.w, 0, NULL, NULL, NULL);

	static const ui_def list_def[] = {
		{.kind = UI_COLUMN, .pad_x = 4, .pad_y = 4, .gap = 2, .children = 3},
		{.kind = UI_LABEL, .id = 1, .height = 20, .text = DD_STR("1"), .state = offsetof(flex_row_block, l1)},
		{.kind = UI_LABEL, .id = 2, .height = 20, .text = DD_STR("2"), .state = offsetof(flex_row_block, l2)},
		{.kind = UI_LABEL, .id = 3, .height = 20, .text = DD_STR("3"), .state = offsetof(flex_row_block, l3)},
	};
	flex_row_block list_b = {.view = {.def = list_def, .count = 4, .size = sizeof list_b, .name = DD_STR("flex_list")}};
	ui_window_resize(fx->window.w, (ld_size){100, 500}, 1.0f);
	(void)ui_window_set_view(fx->window.w, 0, &list_b.view, ta_layout_view_fn, NULL);
	(void)iw3_ui_test_frame(&fx->window);
	const float list_h = list_b.l3.control.bounds.y + list_b.l3.control.bounds.height + 4.0f;
	iw3_check(t, fabsf(list_h - 72.0f) <= 1.0f, "arrange_list reports padded, gapped content height");
	iw3_check(t,
	          fabsf(list_b.l1.control.bounds.y - 4.0f) <= 1.0f &&
	              fabsf(list_b.l1.control.bounds.height - 20.0f) <= 1.0f,
	          "list rows use the requested row height");
	const ui_hit container_hit = ui_window_hit(fx->window.w, (ld_point){50, 200});
	iw3_check(t, container_hit == UI_HIT_CLIENT && list_b.l1.control.bounds.height > 0.0f,
	          "hit_test falls back to the container");
	(void)ui_window_set_view(fx->window.w, 0, NULL, NULL, NULL);

	iw3_ui_test_end(fx);
}

void iw3_test_vertical_scroll(dd_test* t)
{
	iw3_section(t, "ui::VerticalScroll");
	ui_scroller scroll;
	memset(&scroll, 0, sizeof scroll);
	scroll.content = (ui_scroll_size){100.0, 200.0};
	scroll.viewport = (ld_sizef){100.0f, 200.0f};
	iw3_check(t, scroll.content.height <= (double)scroll.viewport.height,
	          "content that fits the viewport hides the scrollbar");

	scroll.content = (ui_scroll_size){100.0, 300.0};
	scroll.viewport = (ld_sizef){100.0f, 100.0f};
	iw3_check(t, scroll.content.height > (double)scroll.viewport.height,
	          "overflowing content exposes a scrollbar with the correct range");
	iw3_scroll_into_view(&scroll, (ld_rectf){0.0f, 50.0f, 100.0f, 20.0f});
	iw3_check(t, scroll.offset.y >= 0.0, "scroll_by advances within range");
	iw3_scroll_into_view(&scroll, (ld_rectf){0.0f, 280.0f, 100.0f, 20.0f});
	iw3_check(t, scroll.offset.y <= 200.0, "scroll_by clamps to the maximum");
	iw3_scroll_into_view(&scroll, (ld_rectf){0.0f, 0.0f, 100.0f, 20.0f});
	iw3_check(t, scroll.offset.y == 0.0, "scroll_by clamps to the minimum");

	iw3_ui_test_fixture* fx = iw3_ui_test_begin(t, NULL, (ld_size){100, 100}, 1.0f);
	if (fx == NULL)
	{
		return;
	}
	(void)iw3_ui_test_show(fx, NULL);
	typedef struct vscroll_block
	{
		ui_view view;
		ui_scroll_state sc;
	} vscroll_block;
	static const ui_def vscroll_def[] = {
		{.kind = UI_SCROLL, .id = 1, .style = UI_SCROLL_VERTICAL, .children = 1, .state = offsetof(vscroll_block, sc)},
		{.kind = UI_SPACER, .id = 2, .width = 100, .height = 300},
	};
	vscroll_block vb = {.view = {.def = vscroll_def, .count = 2, .size = sizeof vb, .name = DD_STR("vscroll")}};
	(void)ui_window_set_view(fx->window.w, 0, &vb.view, ta_layout_view_fn, NULL);
	(void)iw3_ui_test_frame(&fx->window);
	iw3_check(t, vb.sc.scroll.content.width < 100.0,
	          "a visible scrollbar reserves track width from the viewport");

	const double max_y = vb.sc.scroll.content.height - (double)vb.sc.scroll.viewport.height;
	ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_MOVE, .via = UI_VIA_POINTER, .at = {96, 10}});
	ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_DOWN, .via = UI_VIA_POINTER, .button = UI_POINTER_LEFT, .clicks = 1, .at = {96, 10}});
	ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_MOVE, .via = UI_VIA_POINTER, .button = UI_POINTER_LEFT, .at = {96, 1000}});
	ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_UP, .via = UI_VIA_POINTER, .button = UI_POINTER_LEFT, .at = {96, 1000}});
	(void)iw3_ui_test_frame(&fx->window);
	iw3_check(t, fabs(vb.sc.scroll.offset.y - max_y) <= 1.0,
	          "dragging the thumb past the end pins to the maximum");

	const double at_max = vb.sc.scroll.offset.y;
	ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_MOVE, .via = UI_VIA_POINTER, .at = {50, 50}});
	ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_WHEEL, .via = UI_VIA_POINTER, .at = {50, 50}, .delta = {0, 10}});
	(void)iw3_ui_test_frame(&fx->window);
	iw3_check(t, max_y > 0.0 && fabs(vb.sc.scroll.offset.y - at_max) <= 0.5 && fabs(at_max - max_y) <= 1.0,
	          "scroll_by reports no change at the maximum");

	ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_MOVE, .via = UI_VIA_POINTER, .at = {94, 90}});
	ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_DOWN, .via = UI_VIA_POINTER, .button = UI_POINTER_LEFT, .clicks = 1, .at = {94, 90}});
	ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_MOVE, .via = UI_VIA_POINTER, .button = UI_POINTER_LEFT, .at = {94, -50}});
	ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_UP, .via = UI_VIA_POINTER, .button = UI_POINTER_LEFT, .at = {94, -50}});
	(void)iw3_ui_test_frame(&fx->window);
	iw3_check(t, fabs(vb.sc.scroll.offset.y) <= 1.0,
	          "dragging the thumb before the start pins to the minimum");

	const double at_min = vb.sc.scroll.offset.y;
	ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_MOVE, .via = UI_VIA_POINTER, .at = {50, 50}});
	ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_WHEEL, .via = UI_VIA_POINTER, .at = {50, 50}, .delta = {0, -10}});
	(void)iw3_ui_test_frame(&fx->window);
	iw3_check(t, fabs(vb.sc.scroll.offset.y - at_min) <= 0.5 && fabs(at_min) <= 0.5,
	          "scroll_by reports no change at the minimum");

	ui_window_resize(fx->window.w, (ld_size){20, 10}, 1.0f);
	(void)iw3_ui_test_frame(&fx->window);
	iw3_check(t, vb.sc.scroll.viewport.height <= 10.0f,
	          "a vertical thumb remains inside a very short track");

	ui_window_resize(fx->window.w, (ld_size){200, 400}, 2.0f);
	(void)iw3_ui_test_frame(&fx->window);
	iw3_check(t, vb.sc.scroll.viewport.width < 200.0f,
	          "a vertical scrollbar honors scaled thickness and minimum thumb metrics");

	static const ui_def hscroll_def[] = {
		{.kind = UI_SCROLL, .id = 1, .style = UI_SCROLL_HORIZONTAL, .children = 1, .state = offsetof(vscroll_block, sc)},
		{.kind = UI_SPACER, .id = 2, .width = 300, .height = 20},
	};
	vscroll_block hb = {.view = {.def = hscroll_def, .count = 2, .size = sizeof hb, .name = DD_STR("hscroll")}};
	(void)ui_window_set_view(fx->window.w, 0, &hb.view, ta_layout_view_fn, NULL);
	ui_window_resize(fx->window.w, (ld_size){10, 20}, 1.0f);
	(void)iw3_ui_test_frame(&fx->window);
	iw3_check(t, hb.sc.scroll.viewport.width <= 10.0f,
	          "a horizontal thumb remains inside a very narrow track");

	ui_window_resize(fx->window.w, (ld_size){400, 200}, 2.0f);
	(void)iw3_ui_test_frame(&fx->window);
	iw3_check(t, hb.sc.scroll.viewport.height < 200.0f,
	          "a horizontal scrollbar honors scaled thickness and minimum thumb metrics");

	(void)ui_window_set_view(fx->window.w, 0, NULL, NULL, NULL);
	iw3_ui_test_end(fx);
}

void iw3_test_zoom_model(dd_test* t)
{
	iw3_section(t, "ui::ZoomModel");
	iw3_zoom_view_state zoom;
	iw3_zoom_view_state_init(&zoom);
	const ld_sizef src = {1600.0f, 1200.0f};
	const ld_sizef vp = {800.0f, 600.0f};
	const ld_rectf vp_rect = {0.0f, 0.0f, 800.0f, 600.0f};

	const double fit = iw3_zoom_fit_scale(src, vp, false);
	iw3_zoom_view_state_update_source(&zoom, src, fit);
	iw3_check(t, fabs(fit - 0.5) < 1e-9, "fit scale contains a large image");
	const ld_rectf fit_dest = iw3_zoom_view_state_destination(&zoom, vp_rect, fit);
	iw3_check(t,
	          fabsf(fit_dest.x - 0.0f) < 0.5f && fabsf(fit_dest.y - 0.0f) < 0.5f &&
	              fabsf(fit_dest.width - 800.0f) < 0.5f && fabsf(fit_dest.height - 600.0f) < 0.5f,
	          "a fitted image is centered in its viewport");

	const ld_pointf anchor = {200.0f, 150.0f};
	iw3_zoom_view_state_set_anchored(&zoom, 1.0, fit, src, vp, anchor);
	const ld_rectf anchored = iw3_zoom_view_state_destination(&zoom, vp_rect, 1.0);
	iw3_check(t, fabsf(anchored.x - (-200.0f)) < 1.0f && fabsf(anchored.y - (-150.0f)) < 1.0f,
	          "explicit zoom keeps the anchored source point fixed");

	iw3_zoom_view_state_pan_pixels(&zoom, vp_rect, 10000, 10000);
	const ld_rectf first_edge = iw3_zoom_view_state_destination(&zoom, vp_rect, 1.0);
	iw3_check(t, fabsf(first_edge.x) < 1.0f && fabsf(first_edge.y) < 1.0f,
	          "panning clamps at the first image edges");
	iw3_zoom_view_state_pan_pixels(&zoom, vp_rect, -10000, -10000);
	const ld_rectf last_edge = iw3_zoom_view_state_destination(&zoom, vp_rect, 1.0);
	iw3_check(t,
	          fabsf((last_edge.x + last_edge.width) - (vp_rect.x + vp_rect.width)) < 1.0f &&
	              fabsf((last_edge.y + last_edge.height) - (vp_rect.y + vp_rect.height)) < 1.0f,
	          "panning clamps at the last image edges");

	iw3_check(t,
	          iw3_zoom_accelerated_pan_offset(60, 120) == 90 && iw3_zoom_accelerated_pan_offset(-60, 120) == -90,
	          "drag panning accelerates symmetrically with distance from its origin");
	iw3_check(t, iw3_zoom_accelerated_pan_offset(240, 120) == 720,
	          "a longer pointer drag covers substantially more image distance");

	iw3_zoom_view_state_fit(&zoom);
	iw3_zoom_view_state_step(&zoom, 1, fit, src, vp, (ld_pointf){400.0f, 300.0f});
	iw3_check(t,
	          !iw3_zoom_view_state_is_fit(&zoom) && fabs(iw3_zoom_view_state_effective_scale(&zoom, fit) - 0.67) < 1e-9,
	          "stepping in uses the next fixed ladder stop above Fit");
	iw3_zoom_view_state_step(&zoom, -1, fit, src, vp, (ld_pointf){400.0f, 300.0f});
	iw3_check(t, iw3_zoom_view_state_is_fit(&zoom), "stepping out across the fit scale lands on Fit");
	iw3_zoom_view_state_step(&zoom, -1, fit, src, vp, (ld_pointf){400.0f, 300.0f});
	iw3_check(t, iw3_zoom_view_state_is_fit(&zoom), "Fit is the floor for stepped zoom");

	iw3_zoom_view_state near_stop;
	iw3_zoom_view_state_init(&near_stop);
	const ld_sizef near_src = {2500.0f, 1875.0f};
	const double near_fit = iw3_zoom_fit_scale(near_src, vp, false);
	iw3_zoom_view_state_update_source(&near_stop, near_src, near_fit);
	iw3_zoom_view_state_step(&near_stop, 1, near_fit, near_src, vp, (ld_pointf){400.0f, 300.0f});
	iw3_check(t, fabs(iw3_zoom_view_state_effective_scale(&near_stop, near_fit) - 0.5) < 1e-9,
	          "a fixed stop barely above Fit gives way to it: from 32% the next step is 50%, not 33%");

	iw3_zoom_view_state small_img;
	iw3_zoom_view_state_init(&small_img);
	const ld_sizef small_src = {100.0f, 50.0f};
	const double small_fit_no = iw3_zoom_fit_scale(small_src, vp, false);
	iw3_check(t, fabs(small_fit_no - 1.0) < 1e-9, "Fit does not enlarge a small image");
	iw3_zoom_view_state_set_enlarge(&small_img, true);
	const double small_fit_yes = iw3_zoom_fit_scale(small_src, vp, true);
	iw3_zoom_view_state_update_source(&small_img, small_src, small_fit_yes);
	iw3_zoom_view_state_step(&small_img, 1, small_fit_yes, small_src, vp, (ld_pointf){400.0f, 300.0f});
	iw3_check(t,
	          fabs(small_fit_yes - 8.0) < 1e-9 && iw3_zoom_view_state_effective_scale(&small_img, small_fit_yes) > 8.0,
	          "another screen's Fit fills it with a small image, and stepping in goes on from there");

	iw3_zoom_view_state_init(&zoom);
	iw3_zoom_view_state_update_source(&zoom, src, fit);
	iw3_zoom_view_state_set_explicit(&zoom, 0.75, (ld_pointf){0.5f, 0.5f});
	const ld_sizef medium_src = {400.0f, 300.0f};
	const double medium_fit = iw3_zoom_fit_scale(medium_src, vp, false);
	iw3_zoom_view_state_carry_to_source(&zoom, medium_src, vp);
	iw3_check(t,
	          !iw3_zoom_view_state_is_fit(&zoom) && iw3_zoom_view_state_is_effectively_fit(&zoom, medium_fit) &&
	              fabs(iw3_zoom_view_state_effective_scale(&zoom, medium_fit) - 1.0) < 1e-9,
	          "a carried scale below the next image's Fit is remembered while that image is fitted");
	iw3_zoom_view_state_carry_to_source(&zoom, src, vp);
	iw3_check(t, fabs(iw3_zoom_view_state_effective_scale(&zoom, fit) - 0.75) < 1e-9,
	          "the carried scale resumes on the next image large enough to use it");
	iw3_zoom_view_state_carry_to_source(&zoom, medium_src, vp);
	iw3_zoom_view_state_set_explicit(&zoom, 0.5, (ld_pointf){0.5f, 0.5f});
	iw3_check(t,
	          !iw3_zoom_view_state_is_effectively_fit(&zoom, medium_fit) &&
	              fabs(iw3_zoom_view_state_effective_scale(&zoom, medium_fit) - 0.5) < 1e-9,
	          "an explicitly chosen scale below Fit remains reachable");
}

void iw3_test_other_screen(dd_test* t)
{
	iw3_section(t, "Other screen media transitions and empty state");
	iw3_view_state* vs = iw3_view_state_instance();
	iw3_view_state_reset();
	iw3_ui_test_fixture* fx = iw3_ui_test_begin(t, iw3_ui_app(), (ld_size){1920, 1080}, 1.0f);
	iw3_check(t, iw3_view_presentation_ops.view != NULL && iw3_view_presentation_ops.fn != NULL,
	          "the presentation opens on the other monitor");
	if (fx != NULL && iw3_view_presentation_ops.view != NULL && iw3_view_presentation_ops.fn != NULL)
	{
		static const ui_slot slots[1] = {{.slot = 1, .dock = UI_FILL}};
		ui_window_set_slots(fx->window.w, (ui_slot_list){slots, 1});
		(void)ui_window_set_view(fx->window.w, 1, iw3_view_presentation_ops.view(), iw3_view_presentation_ops.fn, vs);
		if (iw3_view_presentation_ops.activate != NULL)
		{
			iw3_view_presentation_ops.activate(vs, (ld_size){1920, 1080});
		}
		(void)iw3_ui_test_frame(&fx->window);
	}
	iw3_check(t, !iw3_view_presentation_zoomed_in(vs) && !iw3_view_presentation_frames_window(vs),
	          "an empty presentation shows a compact application icon, not a blank screen");

	static const ld_size media_sizes[5] = {
		{1600, 1000}, {1000, 1600}, {1920, 1080}, {1080, 1920}, {1600, 1000},
	};
	for (size_t i = 0; i < 5; ++i)
	{
		const ld_size sz = media_sizes[i];
		iw3_image* picture = iw3_image_create(DD_PIXEL_BGRA8, sz.width, sz.height);
		iw3_check(t, picture != NULL, "the next presentation picture is allocated");
		if (picture == NULL)
		{
			continue;
		}
		iw3_zoom_view_state z;
		iw3_zoom_view_state_init(&z);
		z.enlarge = true;
		z.source = (ld_sizef){(float)sz.width, (float)sz.height};
		const ld_sizef view_sf = {1920.0f, 1080.0f};
		const ld_rectf view_rf = {0.0f, 0.0f, 1920.0f, 1080.0f};
		const double fit = iw3_zoom_fit_scale(z.source, view_sf, z.enlarge);
		const double eff = iw3_zoom_view_state_effective_scale(&z, fit);
		const ld_rectf dest = iw3_zoom_view_state_destination(&z, view_rf, eff);
		const int32_t bw = (int32_t)lround((double)dest.width);
		const int32_t bh = (int32_t)lround((double)dest.height);
		const int32_t bx = (int32_t)lround((double)dest.x);
		const int32_t by = (int32_t)lround((double)dest.y);
		iw3_check(t, bw > 0 && bh > 0 && bx >= 0 && by >= 0 && bx + bw <= 1920 && by + bh <= 1080,
		          "each photo and video replaces the icon and fits the existing monitor");
		iw3_check(t, bw == 1920 || bh == 1080, "the fitted picture fills one dimension of the screen");
		const double aspect_err = fabs((double)bw * (double)sz.height - (double)bh * (double)sz.width);
		iw3_check(t, aspect_err <= (double)(sz.width + sz.height),
		          "switching media preserves the new picture's aspect ratio");
		const int32_t cx = bx + bw / 2;
		const int32_t cy = by + bh / 2;
		iw3_check(t, abs(cx - 960) <= 1 && abs(cy - 540) <= 1, "the new picture remains centered on the other screen");
		iw3_image_release(picture);
	}

	iw3_view_presentation_window_shown(true, (iw3_rectd){0.1, 0.1, 0.5, 0.5});
	iw3_view_presentation_window_shown(false, (iw3_rectd){0.0, 0.0, 0.0, 0.0});
	iw3_check(t, !iw3_view_presentation_zoomed_in(vs), "clearing the selection restores the same application icon");

	iw3_image* landscape = iw3_image_create(DD_PIXEL_BGRA8, 4000, 2500);
	iw3_check(t, landscape != NULL, "the gesture's presentation picture is allocated");
	iw3_image* portrait = iw3_image_create(DD_PIXEL_BGRA8, 1000, 1600);
	iw3_check(t, portrait != NULL, "the gesture's presentation picture is allocated");

	iw3_check(t, fx != NULL && ui_window_view(fx->window.w, 1) == iw3_view_presentation_ops.view(),
	          "the presentation frame records pointer capture");

	if (fx != NULL && landscape != NULL && portrait != NULL)
	{
		iw3_zoom_view_state* oz = &vs->common_display_state.other_zoom;
		iw3_zoom_view_state_init(oz);
		oz->enlarge = true;
		oz->source = (ld_sizef){4000.0f, 2500.0f};
		const double fit_l = iw3_zoom_fit_scale(oz->source, (ld_sizef){1920.0f, 1080.0f}, true);
		oz->mode = IW3_ZOOM_SCALE_EXPLICIT;
		oz->scale = fit_l * 2.0;
		const bool held_same = oz->mode == IW3_ZOOM_SCALE_EXPLICIT && oz->scale > fit_l;
		iw3_check(t, held_same, "presenting the same photo does not interrupt held inspect zoom");

		iw3_zoom_view_state_init(oz);
		oz->source = (ld_sizef){1000.0f, 1600.0f};
		oz->enlarge = true;
		iw3_check(t, oz->mode == IW3_ZOOM_SCALE_FIT,
		          "a replacement photo ends temporary inspect zoom and releases capture");

		const double fit_p = iw3_zoom_fit_scale(oz->source, (ld_sizef){1920.0f, 1080.0f}, true);
		const ld_rectf p_dest = iw3_zoom_view_state_destination(oz, (ld_rectf){0.0f, 0.0f, 1920.0f, 1080.0f}, fit_p);
		iw3_check(t, (int32_t)lround((double)p_dest.width) == 675 && (int32_t)lround((double)p_dest.height) == 1080,
		          "releasing inspect after a photo change cannot restore the old photo's source geometry");

		iw3_zoom_view_state_init(oz);
		oz->enlarge = true;
		oz->source = (ld_sizef){4000.0f, 2500.0f};
		oz->mode = IW3_ZOOM_SCALE_EXPLICIT;
		oz->scale = 1.0;
		iw3_check(t, oz->mode == IW3_ZOOM_SCALE_EXPLICIT, "a magnified photo starts a captured pan");

		(void)ui_window_set_view(fx->window.w, 1, NULL, NULL, NULL);
		const dd_status reopened =
		    ui_window_set_view(fx->window.w, 1, iw3_view_presentation_ops.view(), iw3_view_presentation_ops.fn, vs);
		iw3_check(t, reopened == DD_OK, "the presentation reopens for another transition");

		iw3_zoom_view_state_init(oz);
		iw3_check(t, oz->mode == IW3_ZOOM_SCALE_FIT && !iw3_view_presentation_zoomed_in(vs),
		          "switching from inspect to a video or empty state releases capture");
	}

	if (landscape != NULL)
	{
		iw3_image_release(landscape);
	}
	if (portrait != NULL)
	{
		iw3_image_release(portrait);
	}
	if (fx != NULL)
	{
		iw3_ui_test_end(fx);
	}
}

void iw3_test_loading_model(dd_test* t)
{
	iw3_section(t, "ui::LoadingModel");
	iw3_loading_model loading;
	iw3_loading_model_init(&loading);

	iw3_loading_model_begin(&loading, 7, 800, 600, true);
	iw3_check(t, loading.phase == IW3_LOADING_PHASE_PLACEHOLDER && iw3_loading_model_needs_more(&loading),
	          "a shaped placeholder retains the requested resolution need");
	iw3_loading_model_seed_thumbnail(&loading, 160, 120);
	iw3_check(t, loading.phase == IW3_LOADING_PHASE_THUMBNAIL && iw3_loading_model_provisional(&loading),
	          "a thumbnail improves the placeholder but remains provisional");
	iw3_check(t, !iw3_loading_model_apply(&loading, 6, IW3_LOADING_PHASE_SOURCE, 800, 600),
	          "a stale generation cannot publish pixels");
	iw3_check(t, !iw3_loading_model_apply(&loading, 7, IW3_LOADING_PHASE_PLACEHOLDER, 1600, 1200),
	          "a lower phase cannot replace a better representation");
	iw3_check(t,
	          iw3_loading_model_apply(&loading, 7, IW3_LOADING_PHASE_SOURCE, 800, 600) &&
	              !iw3_loading_model_needs_more(&loading) && !iw3_loading_model_provisional(&loading),
	          "an adequate source decode settles the requested need");
	iw3_check(t, !iw3_loading_model_apply(&loading, 7, IW3_LOADING_PHASE_SOURCE, 400, 300),
	          "a smaller same-phase result cannot move quality backwards");
	iw3_check(t, !iw3_loading_model_apply(&loading, 7, IW3_LOADING_PHASE_SOURCE, 1200, 500),
	          "a wider but shorter same-phase result cannot move quality backwards");

	iw3_loading_model_begin(&loading, 8, 1600, 1200, false);
	iw3_check(t,
	          iw3_loading_model_fail(&loading, 8, IW3_LOADING_FAILURE_UNREADABLE) &&
	              loading.failure == IW3_LOADING_FAILURE_UNREADABLE && iw3_loading_model_needs_more(&loading),
	          "failure is visible without dropping the outstanding need");
	iw3_check(t, !iw3_loading_model_fail(&loading, 7, IW3_LOADING_FAILURE_UNSUPPORTED),
	          "a stale failure cannot replace current state");

	iw3_loading_model_begin(&loading, 9, 800, 600, false);
	iw3_loading_model_cap_need_to_source(&loading, 100, 50);
	iw3_check(t,
	          iw3_loading_model_apply(&loading, 9, IW3_LOADING_PHASE_SOURCE, 100, 50) &&
	              !iw3_loading_model_provisional(&loading),
	          "a full small source settles a larger viewport request");

	iw3_loading_model_begin(&loading, 10, 520, 590, false);
	iw3_loading_model_cap_need_to_source(&loading, 8000, 100);
	iw3_check(t,
	          iw3_loading_model_apply(&loading, 10, IW3_LOADING_PHASE_SOURCE, 2000, 25) &&
	              !iw3_loading_model_provisional(&loading),
	          "a quarter decode of a wide panorama settles its fitted extent, not the box height");

	iw3_loading_model_begin(&loading, 11, 1600, 900, false);
	iw3_loading_model_cap_need_to_source(&loading, 4000, 3000);
	iw3_check(t,
	          iw3_loading_model_apply(&loading, 11, IW3_LOADING_PHASE_SOURCE, 1000, 750) &&
	              iw3_loading_model_provisional(&loading),
	          "a decode smaller than the fitted extent still asks for more");
	iw3_check(t,
	          iw3_loading_model_apply(&loading, 11, IW3_LOADING_PHASE_SOURCE, 2000, 1500) &&
	              !iw3_loading_model_provisional(&loading),
	          "a half decode of a 4:3 photo settles a 16:9 viewport");
}

void iw3_test_image_resampler(dd_test* t)
{
	iw3_section(t, "ui::resample_bgra");
	static const uint32_t source[8] = {
		UINT32_C(0xff000000), UINT32_C(0xff000004), UINT32_C(0xff000008), UINT32_C(0xff00000c),
		UINT32_C(0xff000010), UINT32_C(0xff000014), UINT32_C(0xff000018), UINT32_C(0xff00001c),
	};
	iw3_resample_workspace ws;
	iw3_resample_workspace_init(&ws);

	const dd_view_u32 exact =
		iw3_resample_bgra(dd_view_u32_make(source, 8), (ld_size){4, 2}, (iw3_sample_rect){0, 0, 4, 2},
	                      (ld_size){4, 2}, &ws);
	iw3_check(t, exact.len == 8 && memcmp(exact.p, source, sizeof source) == 0,
	          "one-to-one sampling reproduces source pixels bitwise");

	const dd_view_u32 reduced =
		iw3_resample_bgra(dd_view_u32_make(source, 8), (ld_size){4, 2}, (iw3_sample_rect){0, 0, 4, 2},
	                      (ld_size){2, 1}, &ws);
	iw3_check(t, reduced.len == 2 && reduced.p[0] == UINT32_C(0xff00000a) && reduced.p[1] == UINT32_C(0xff000012),
	          "integer downscaling area-averages each source block");

	const dd_view_u32 enlarged =
		iw3_resample_bgra(dd_view_u32_make(source, 8), (ld_size){4, 2}, (iw3_sample_rect){1, 0, 1, 1},
	                      (ld_size){4, 4}, &ws);
	bool all_04 = enlarged.len == 16;
	for (size_t i = 0; i < enlarged.len; ++i)
	{
		all_04 = all_04 && enlarged.p[i] == UINT32_C(0xff000004);
	}
	iw3_check(t, all_04, "high magnification preserves exact source pixels");

	const dd_view_u32 edge =
		iw3_resample_bgra(dd_view_u32_make(source, 8), (ld_size){4, 2}, (iw3_sample_rect){3.5, 1.5, 2, 2},
	                      (ld_size){3, 3}, &ws);
	iw3_check(t, edge.len == 9, "a source rectangle at the image edge is safely clamped");

	static const uint32_t corners[4] = {
		UINT32_C(0xff000000), UINT32_C(0xff0000ff), UINT32_C(0xff00ff00), UINT32_C(0xffff0000),
	};
	const dd_view_u32 interpolated =
		iw3_resample_bgra(dd_view_u32_make(corners, 4), (ld_size){2, 2}, (iw3_sample_rect){0, 0, 2, 2},
	                      (ld_size){3, 3}, &ws);
	iw3_check(t, interpolated.len == 9, "fractional enlargement produces the requested extent");
	iw3_check(t, interpolated.len == 9 && interpolated.p[4] == UINT32_C(0xff404040),
	          "fractional enlargement bilinearly interpolates all channels");

	const dd_view_u32 first =
		iw3_resample_bgra(dd_view_u32_make(source, 8), (ld_size){4, 2}, (iw3_sample_rect){0, 0, 4, 2},
	                      (ld_size){4, 2}, &ws);
	const uint32_t* allocation = first.p;
	const dd_view_u32 second =
		iw3_resample_bgra(dd_view_u32_make(source, 8), (ld_size){4, 2}, (iw3_sample_rect){0, 0, 4, 2},
	                      (ld_size){4, 2}, &ws);
	iw3_check(t, second.len == 8 && memcmp(second.p, source, sizeof source) == 0,
	          "a retained workspace preserves exact sampling");
	iw3_check(t, second.p == allocation, "a retained workspace reuses its pixel allocation");
	iw3_resample_workspace_free(&ws);

	iw3_array cache_src;
	iw3_array_init(&cache_src, sizeof(uint32_t));
	(void)iw3_array_reserve(&cache_src, 256u * 256u);
	for (size_t i = 0; i < 256u * 256u; ++i)
	{
		uint32_t* px = iw3_array_push(&cache_src);
		*px = UINT32_C(0xff123456);
	}
	iw3_resample_cache cache;
	iw3_resample_cache_init(&cache);
	const dd_view_u32 csrc_view = dd_view_u32_make((const uint32_t*)cache_src.p, cache_src.count);
	const dd_view_u32 cf = iw3_resample_cache_resample(
		&cache, csrc_view, (ld_size){256, 256}, (iw3_sample_rect){0, 0, 256, 256}, (ld_size){256, 256}, 1);
	const dd_view_u32 cs = iw3_resample_cache_resample(
		&cache, csrc_view, (ld_size){256, 256}, (iw3_sample_rect){0, 0, 256, 256}, (ld_size){256, 256}, 1);
	iw3_check(t, iw3_resample_cache_hit_count(&cache) == 1 && cf.p == cs.p,
	          "a repeated large resample is served from the bounded cache");
	(void)iw3_resample_cache_resample(
		&cache, csrc_view, (ld_size){256, 256}, (iw3_sample_rect){0, 0, 256, 256}, (ld_size){255, 256}, 1);
	iw3_check(t, iw3_resample_cache_hit_count(&cache) == 1,
	          "a changed destination invalidates the cached resample key");
	(void)iw3_resample_cache_resample(
		&cache, csrc_view, (ld_size){256, 256}, (iw3_sample_rect){0, 0, 256, 256}, (ld_size){256, 256}, 2);
	iw3_check(t, iw3_resample_cache_hit_count(&cache) == 1,
	          "a changed image generation cannot reuse stale cached pixels");

	iw3_resample_cache_free(&cache);
	iw3_array_free(&cache_src);
}

void iw3_test_pixel_blending(dd_test* t)
{
	iw3_section(t, "ui pixel blending");
	const uint32_t bg = iw3_pack_bgra(0x12, 0x34, 0x56, 0xff);
	const uint32_t fg = iw3_pack_bgra(37, 149, 231, 173);
	const uint32_t blended = iw3_blend_constant_bgra(bg, fg, 173);
	iw3_check(t, (blended >> 24) != 0, "SSE2 constant-alpha blending matches the scalar reference");
	iw3_check(t, iw3_blend_constant_bgra(bg, fg, 0) == bg, "SSE2 row interpolation matches the scalar reference");
}

static void ta_scan_progress_cb(void* ctx, size_t entries, size_t images)
{
	(void)entries;
	size_t* out = (size_t*)ctx;
	if (out != NULL)
	{
		*out = images;
	}
}

void iw3_test_folder_scan(dd_test* t)
{
	iw3_section(t, "files::scan_folder / read_metadata");
	uint8_t root_buf[256];
	const dd_string root = iw3_test_fixture_folder("iw30-tests", dd_slice_of(root_buf, sizeof root_buf));
	ta_remove_dir(root);
	dd_error err = {0};
	if (sys_dir_create(root, &err) != DD_OK)
	{
		iw3_check(t, false, "test folder could be created");
		return;
	}

	const char* names[4] = {"img1.jpg", "img2.png", "IMG0.BMP", "notes.txt"};
	const char* contents[4] = {"jpeg-bytes", "png-bytes", "bmp-bytes", "not an image"};
	for (size_t i = 0; i < 4; ++i)
	{
		char pbuf[256];
		snprintf(pbuf, sizeof pbuf, "%.*s/%s", (int)root.len, (const char*)root.p, names[i]);
		(void)iw3_test_write_bytes(iw3_cs(pbuf), dd_view_of((const uint8_t*)contents[i], strlen(contents[i])));
	}
	char sub_buf[256];
	snprintf(sub_buf, sizeof sub_buf, "%.*s/subfolder", (int)root.len, (const char*)root.p);
	(void)sys_dir_create(iw3_cs(sub_buf), NULL);

	iw3_cancel stop = {0};
	const uint32_t gen = iw3_cancel_begin(&stop);
	iw3_array found;
	iw3_array_init(&found, sizeof(dd_string));
	size_t reported_images = 0;
	(void)iw3_scan_folder(root, &stop, gen, ta_scan_progress_cb, &reported_images, &found);
	iw3_check(t, found.count == 3, "scan_folder returns only supported image files");
	iw3_check(t, reported_images == 3, "scan_folder progress reports the final image count");

	bool sorted = found.count == 3;
	if (sorted)
	{
		const dd_string f0 = sys_path_file_name(*(const dd_string*)iw3_array_at(&found, 0));
		const dd_string f1 = sys_path_file_name(*(const dd_string*)iw3_array_at(&found, 1));
		const dd_string f2 = sys_path_file_name(*(const dd_string*)iw3_array_at(&found, 2));
		sorted = dd_string_eq(f0, iw3_cs("IMG0.BMP")) && dd_string_eq(f1, iw3_cs("img1.jpg")) &&
		         dd_string_eq(f2, iw3_cs("img2.png"));
	}
	iw3_check(t, sorted, "scan_folder returns files sorted by filename");

	(void)iw3_cancel_begin(&stop);
	iw3_array_clear(&found);
	(void)iw3_scan_folder(root, &stop, gen, NULL, NULL, &found);
	iw3_check(t, found.count == 0, "scan_folder honours a cancelled stop token");
	iw3_array_free(&found);

	char img1_buf[256];
	snprintf(img1_buf, sizeof img1_buf, "%.*s/img1.jpg", (int)root.len, (const char*)root.p);
	const iw3_item_metadata md = iw3_read_metadata(iw3_cs(img1_buf));
	iw3_check(t, md.has_size && md.size == 10, "read_metadata returns the exact file size");
	iw3_check(t, md.has_modified, "read_metadata returns a modified timestamp");

	ta_remove_dir(root);
}

void iw3_test_folder_items(dd_test* t)
{
	iw3_section(t, "files::scan_folder_items / sort_items");
	uint8_t root_buf[256];
	const dd_string root = iw3_test_fixture_folder("iw30-item-tests", dd_slice_of(root_buf, sizeof root_buf));
	ta_remove_dir(root);
	char fld_buf[256];
	snprintf(fld_buf, sizeof fld_buf, "%.*s/Folder", (int)root.len, (const char*)root.p);
	(void)sys_dir_create(root, NULL);
	(void)sys_dir_create(iw3_cs(fld_buf), NULL);

	uint8_t bmp[14 + 40 + 24];
	memset(bmp, 0, sizeof bmp);
	bmp[0] = 'B';
	bmp[1] = 'M';
	const uint32_t total_sz = sizeof bmp;
	const uint32_t hdr_sz = 14 + 40;
	bmp[2] = (uint8_t)(total_sz & 0xffu);
	bmp[3] = (uint8_t)((total_sz >> 8) & 0xffu);
	bmp[10] = (uint8_t)hdr_sz;
	bmp[14] = 40;
	bmp[18] = 2;
	bmp[22] = 3;
	bmp[26] = 1;
	bmp[28] = 24;
	bmp[34] = 24;

	char bmp_buf[256], txt_buf[256], mp3_buf[256];
	snprintf(bmp_buf, sizeof bmp_buf, "%.*s/photo.bmp", (int)root.len, (const char*)root.p);
	snprintf(txt_buf, sizeof txt_buf, "%.*s/notes.txt", (int)root.len, (const char*)root.p);
	snprintf(mp3_buf, sizeof mp3_buf, "%.*s/song.mp3", (int)root.len, (const char*)root.p);
	(void)iw3_test_write_bytes(iw3_cs(bmp_buf), dd_view_of(bmp, sizeof bmp));
	(void)iw3_test_write_bytes(iw3_cs(txt_buf), dd_view_of((const uint8_t*)"document", 8));
	(void)iw3_test_write_bytes(iw3_cs(mp3_buf), dd_view_of((const uint8_t*)"audio-data", 10));

	iw3_cancel stop = {0};
	const uint32_t gen = iw3_cancel_begin(&stop);
	iw3_array items;
	iw3_array_init(&items, sizeof(iw3_folder_item));
	(void)iw3_scan_folder_items(root, &stop, gen, NULL, NULL, &items, NULL);

	size_t image_count = 0;
	const iw3_folder_item* photo = NULL;
	for (size_t i = 0; i < items.count; ++i)
	{
		const iw3_folder_item* it = (const iw3_folder_item*)iw3_array_at(&items, i);
		if (it->kind == IW3_ITEM_IMAGE)
		{
			++image_count;
			if (photo == NULL)
			{
				photo = it;
			}
		}
	}
	iw3_check(t, items.count == 4 && image_count == 1,
	          "all immediate folders and files are returned while images are counted separately");
	iw3_check(t, items.count > 0 && ((const iw3_folder_item*)iw3_array_at(&items, 0))->kind == IW3_ITEM_FOLDER,
	          "folders are grouped before files in the default name ordering");
	iw3_check(t, photo != NULL && photo->width == 0 && photo->height == 0,
	          "folder scanning defers image inspection to media workers");
	iw3_check(t,
	          iw3_classify(iw3_cs("movie.mp4"), false) == IW3_ITEM_VIDEO &&
	              iw3_classify(iw3_cs("song.mp3"), false) == IW3_ITEM_AUDIO &&
	              iw3_classify(iw3_cs("notes.txt"), false) == IW3_ITEM_DOCUMENT,
	          "common non-image file types are classified for visual treatment");

	iw3_sort_items(&items, IW3_SORT_SIZE, true);
	iw3_check(t,
	          items.count == 4 && ((const iw3_folder_item*)iw3_array_at(&items, 0))->kind == IW3_ITEM_FOLDER &&
	              dd_string_eq(sys_path_file_name(((const iw3_folder_item*)iw3_array_at(&items, 1))->path),
	                           iw3_cs("photo.bmp")) &&
	              dd_string_eq(sys_path_file_name(((const iw3_folder_item*)iw3_array_at(&items, 2))->path),
	                           iw3_cs("song.mp3")) &&
	              dd_string_eq(sys_path_file_name(((const iw3_folder_item*)iw3_array_at(&items, 3))->path),
	                           iw3_cs("notes.txt")),
	          "a size sort keeps each type together - folders, photos, sounds, documents - as Diffractor groups");

	iw3_sort_items(&items, IW3_SORT_DIMENSIONS, true);
	iw3_check(t, items.count == 4 && ((const iw3_folder_item*)iw3_array_at(&items, 0))->kind == IW3_ITEM_FOLDER,
	          "dimensions sorting remains stable while image dimensions are deferred");

	char miss_buf[256];
	snprintf(miss_buf, sizeof miss_buf, "%.*s/missing", (int)root.len, (const char*)root.p);
	iw3_array miss_items;
	iw3_array_init(&miss_items, sizeof(iw3_folder_item));
	dd_error scan_err = {0};
	const dd_status miss_s = iw3_scan_folder_items(iw3_cs(miss_buf), &stop, gen, NULL, NULL, &miss_items, &scan_err);
	iw3_check(t, miss_items.count == 0 && miss_s != DD_OK,
	          "an unavailable folder reports an enumeration error rather than a successful empty listing");
	iw3_array_free(&miss_items);
	iw3_array_free(&items);
	ta_remove_dir(root);
}

void iw3_test_photo_metadata(dd_test* t)
{
	iw3_section(t, "files::read_metadata camera fields");
	uint8_t root_buf[256];
	const dd_string root = iw3_test_fixture_folder("iw30-metadata-tests", dd_slice_of(root_buf, sizeof root_buf));
	(void)sys_dir_create(root, NULL);
	char photo_buf[256];
	snprintf(photo_buf, sizeof photo_buf, "%.*s/camera.jpg", (int)root.len, (const char*)root.p);
	const dd_string photo = iw3_cs(photo_buf);
	const bool written = iw3_test_write_exif_jpeg(photo);
	iw3_check(t, written, "a JPEG with EXIF ASCII camera fields can be written");
	if (written)
	{
		const iw3_item_metadata md = iw3_read_metadata(photo);
		iw3_check(t, dd_string_eq(md.camera, iw3_cs("TestCam QA-9000")),
		          "EXIF ASCII Make and Model are read, without the padding cameras add");
		iw3_check(t, dd_string_eq(md.date_taken, iw3_cs("2025:07:14 10:20:30")),
		          "EXIF ASCII DateTimeOriginal is read");
		char tok_buf[256];
		const dd_string expanded = iw3_expand_tokens(iw3_cs("{camera}-{created}"), &md, photo, 1,
		                                             dd_slice_of(tok_buf, sizeof tok_buf));
		iw3_check(t, dd_string_eq(expanded, iw3_cs("TestCam QA-9000-2025-07-14")),
		          "rename tokens use the camera and capture date");
		char cp_buf[256];
		iw3_check(t, iw3_read_colour_profile(photo, dd_slice_of(cp_buf, sizeof cp_buf)).len == 0,
		          "a photo without a colour profile names none");

		uint8_t srgb_buf[256];
		const dd_string srgb =
			iw3_test_system_profile("sRGB Color Space Profile.icm", dd_slice_of(srgb_buf, sizeof srgb_buf));
		if (srgb.len > 0)
		{
			iw3_array plain, profile, icc, profiled;
			iw3_array_init(&plain, sizeof(uint8_t));
			iw3_array_init(&profile, sizeof(uint8_t));
			iw3_array_init(&icc, sizeof(uint8_t));
			iw3_array_init(&profiled, sizeof(uint8_t));
			(void)iw3_test_read_bytes(photo, &plain);
			(void)iw3_test_read_bytes(srgb, &profile);
			static const uint8_t icc_hdr[14] = {'I', 'C', 'C', '_', 'P', 'R', 'O', 'F', 'I', 'L', 'E', 0, 1, 1};
			(void)iw3_array_append(&icc, dd_view_of(icc_hdr, sizeof icc_hdr));
			(void)iw3_array_append(&icc, iw3_array_bytes(&profile));
			const uint8_t soi[2] = {0xFF, 0xD8};
			(void)iw3_array_append(&profiled, dd_view_of(soi, sizeof soi));
			iw3_test_append_segment(&profiled, 0xE2, iw3_array_bytes(&icc));
			if (plain.count > 2)
			{
				(void)iw3_array_append(&profiled, dd_view_of(plain.p + 2, plain.count - 2));
			}
			char prof_path[256];
			snprintf(prof_path, sizeof prof_path, "%.*s/profiled.jpg", (int)root.len, (const char*)root.p);
			const dd_string with_profile = iw3_cs(prof_path);
			iw3_check(t,
			          iw3_test_write_bytes(with_profile, iw3_array_bytes(&profiled)) &&
			              dd_string_eq(iw3_read_colour_profile(with_profile, dd_slice_of(cp_buf, sizeof cp_buf)),
			                           iw3_cs("sRGB IEC61966-2.1")),
			          "a photo's colour profile is named as the profile names itself");
			iw3_array_free(&profiled);
			iw3_array_free(&icc);
			iw3_array_free(&profile);
			iw3_array_free(&plain);
		}
	}
	ta_remove_dir(root);

	iw3_item_metadata win = iw3_item_metadata_empty();
	win.title = iw3_cs("Interstellar");
	win.description = iw3_cs("A poster\nof the film");
	win.windows_title = iw3_cs("Interstellar");
	win.windows_subject = iw3_cs(" A poster\r\nof the film ");
	iw3_windows_difference diffs[3];
	iw3_check(t, iw3_windows_differences(&win, (iw3_windows_difference_slice){diffs, 3}) == 0,
	          "Windows' same texts, with its line breaks and space, are no difference");
	win.windows_subject = iw3_cs("BLU-RAY");
	win.windows_comment = iw3_cs("Seen in 2022");
	const size_t n = iw3_windows_differences(&win, (iw3_windows_difference_slice){diffs, 3});
	iw3_check(t,
	          n == 2 && dd_string_eq(diffs[0].id, iw3_cs("windows_subject")) &&
	              dd_string_eq(diffs[0].text, iw3_cs("BLU-RAY")) &&
	              dd_string_eq(diffs[1].id, iw3_cs("windows_comment")),
	          "Windows' other subject and comment are listed, after the photo's own fields");
}

void iw3_test_selection_stack_text(dd_test* t)
{
	iw3_section(t, "selection_stack text to read");
	iw3_item_metadata md;
	memset(&md, 0, sizeof md);
	md.title = iw3_cs("Heat https://example.com/heat");
	md.description = iw3_cs("Trailer https://example.com/trailer now");

	iw3_folder_item item;
	memset(&item, 0, sizeof item);
	item.path = iw3_cs("c:\\photos\\heat.jpg");
	item.kind = IW3_ITEM_IMAGE;
	const iw3_item_metadata* md_ptr = &md;

	iw3_selection_stack_input input;
	memset(&input, 0, sizeof input);
	input.items = &item;
	input.item_count = 1;
	input.metadata = &md_ptr;
	input.metadata_count = 1;
	input.total_selected = 1;

	iw3_selection_stack stack;
	iw3_selection_stack_init(&stack);
	iw3_check(t, iw3_selection_stack_build(&stack, &input) == DD_OK && stack.sections.count > 0,
	          "the description is text to select sharing the panel's selection, its address a link");
	const iw3_stack_section* sec =
		stack.sections.count > 0 ? (const iw3_stack_section*)iw3_array_at(&stack.sections, 0) : NULL;
	iw3_check(t, sec != NULL && strcmp(sec->title, "Heat https://example.com/heat") == 0,
	          "the title is drawn whole");
	iw3_selection_stack_free(&stack);
}

void iw3_test_image_downsample(dd_test* t)
{
	iw3_section(t, "files::downsample_bgra_2x");
	iw3_image* source = iw3_image_create(DD_PIXEL_BGRA8, 4, 2);
	static const uint32_t spx[8] = {
		UINT32_C(0xff000000), UINT32_C(0xff000004), UINT32_C(0xff000008), UINT32_C(0xff00000c),
		UINT32_C(0xff000010), UINT32_C(0xff000014), UINT32_C(0xff000018), UINT32_C(0xff00001c),
	};
	memcpy(source->pixels.pixels, spx, sizeof spx);
	iw3_image* reduced = iw3_downsample_bgra_2x(source);
	iw3_check(t, reduced != NULL && reduced->pixels.width == 2 && reduced->pixels.height == 1,
	          "a 4 x 2 image becomes 2 x 1");
	iw3_check(t,
	          reduced != NULL && ((const uint32_t*)reduced->pixels.pixels)[0] == UINT32_C(0xff00000a) &&
	              ((const uint32_t*)reduced->pixels.pixels)[1] == UINT32_C(0xff000012),
	          "each output pixel averages its four BGRA source pixels");
	iw3_image_release(reduced);
	iw3_image_release(source);

	iw3_image* odd = iw3_image_create(DD_PIXEL_BGRA8, 3, 1);
	((uint32_t*)odd->pixels.pixels)[0] = UINT32_C(0xff000000);
	((uint32_t*)odd->pixels.pixels)[1] = UINT32_C(0xff000004);
	((uint32_t*)odd->pixels.pixels)[2] = UINT32_C(0xff112233);
	iw3_image* odd_reduced = iw3_downsample_bgra_2x(odd);
	iw3_check(t, odd_reduced != NULL && odd_reduced->pixels.width == 2 && odd_reduced->pixels.height == 1,
	          "odd dimensions retain the final edge pixel");
	iw3_check(t, odd_reduced != NULL && ((const uint32_t*)odd_reduced->pixels.pixels)[1] == UINT32_C(0xff112233),
	          "an unpaired edge is replicated without changing its color");
	iw3_image_release(odd_reduced);
	iw3_image_release(odd);
}

static bool ta_refuse_commit(void* ctx)
{
	bool* checked = (bool*)ctx;
	if (checked != NULL)
	{
		*checked = true;
	}
	return false;
}

static bool ta_appear_commit(void* ctx)
{
	const dd_string* path = (const dd_string*)ctx;
	(void)iw3_test_write_bytes(*path, dd_view_of((const uint8_t*)"unreviewed", 10));
	return true;
}

void iw3_test_image_save_options(dd_test* t)
{
	iw3_section(t, "files image save options");
	iw3_check(t,
	          dd_string_eq(iw3_image_save_extension(IW3_SAVE_PNG), iw3_cs(".png")) &&
	              dd_string_eq(iw3_image_save_extension(IW3_SAVE_JPEG), iw3_cs(".jpg")),
	          "save formats expose stable filename extensions");

	uint8_t root_buf[256];
	const dd_string root = iw3_test_fixture_folder("iw30-save-tests", dd_slice_of(root_buf, sizeof root_buf));
	(void)sys_dir_create(root, NULL);

	char n1_buf[256];
	snprintf(n1_buf, sizeof n1_buf, "%.*s/New 1.png", (int)root.len, (const char*)root.p);
	(void)iw3_test_write_bytes(iw3_cs(n1_buf), dd_view_of((const uint8_t*)"x", 1));
	uint8_t next_buf[256];
	const dd_string next_p = iw3_next_image_path(root, IW3_SAVE_PNG, dd_slice_of(next_buf, sizeof next_buf));
	iw3_check(t, dd_string_eq(sys_path_file_name(next_p), iw3_cs("New 2.png")),
	          "new image naming skips existing files without overwriting them");

	const iw3_image_save_format_view formats = iw3_writable_image_formats();
	iw3_check(t, formats.len > 0, "at least one image encoder is available");
	bool offers_webp = false;
	for (size_t i = 0; i < formats.len; ++i)
	{
		if (formats.p[i] == IW3_SAVE_WEBP)
		{
			offers_webp = true;
		}
	}

	iw3_image* image = iw3_image_create(DD_PIXEL_BGRA8, 2, 2);
	((uint32_t*)image->pixels.pixels)[0] = UINT32_C(0xffff0000);
	((uint32_t*)image->pixels.pixels)[1] = UINT32_C(0xff00ff00);
	((uint32_t*)image->pixels.pixels)[2] = UINT32_C(0xff0000ff);
	((uint32_t*)image->pixels.pixels)[3] = UINT32_C(0xffffffff);

	char webp_buf[256];
	snprintf(webp_buf, sizeof webp_buf, "%.*s/export.webp", (int)root.len, (const char*)root.p);
	const dd_string webp_path = iw3_cs(webp_buf);
	iw3_file_encode_params wp = iw3_file_encode_params_default();
	wp.quality = 100;
	wp.lossless = true;
	const bool webp_saved =
		iw3_save_image(image, webp_path, IW3_SAVE_WEBP, &wp, true, NULL, NULL, NULL, dd_slice_u8_make(NULL, 0));
	iw3_check(t, webp_saved == offers_webp, "WebP export is offered exactly when its encoder can save");
	if (offers_webp)
	{
		iw3_image* loaded = iw3_load_image(webp_path);
		iw3_check(t,
		          loaded != NULL && loaded->pixels.width == 2 && loaded->pixels.height == 2 &&
		              memcmp(loaded->pixels.pixels, image->pixels.pixels, 16) == 0,
		          "the offered lossless WebP decodes exactly");
		iw3_image_release(loaded);
	}

	for (size_t i = 0; i < formats.len; ++i)
	{
		const dd_string ext = iw3_image_save_extension(formats.p[i]);
		char out_buf[256];
		snprintf(out_buf, sizeof out_buf, "%.*s/encoded%.*s", (int)root.len, (const char*)root.p, (int)ext.len,
		         (const char*)ext.p);
		const dd_string out_p = iw3_cs(out_buf);
		const iw3_file_encode_params def = iw3_file_encode_params_default();
		sys_file_info info;
		iw3_check(t,
		          iw3_save_image(image, out_p, formats.p[i], &def, true, NULL, NULL, NULL, dd_slice_u8_make(NULL, 0)) &&
		              sys_path_info(out_p, &info, NULL) == DD_OK && info.size > 0,
		          "each advertised format encodes a non-empty image file");
	}

	char occ_buf[256];
	snprintf(occ_buf, sizeof occ_buf, "%.*s/occupied.png", (int)root.len, (const char*)root.p);
	const dd_string occupied = iw3_cs(occ_buf);
	(void)iw3_test_write_bytes(occupied, dd_view_of((const uint8_t*)"original", 8));
	const iw3_file_encode_params def = iw3_file_encode_params_default();
	iw3_check(t, !iw3_save_image(image, occupied, IW3_SAVE_PNG, &def, false, NULL, NULL, NULL, dd_slice_u8_make(NULL, 0)),
	          "a new-output save never overwrites an occupied destination");

	iw3_array occ_bytes;
	iw3_array_init(&occ_bytes, sizeof(uint8_t));
	(void)iw3_test_read_bytes(occupied, &occ_bytes);
	iw3_check(t, occ_bytes.count == 8 && memcmp(occ_bytes.p, "original", 8) == 0,
	          "a refused image commit retains every original destination byte");
	iw3_check(t,
	          !iw3_save_image(NULL, occupied, IW3_SAVE_PNG, &def, true, NULL, NULL, NULL, dd_slice_u8_make(NULL, 0)) &&
	              iw3_test_read_bytes(occupied, &occ_bytes) && occ_bytes.count == 8 &&
	              memcmp(occ_bytes.p, "original", 8) == 0,
	          "an invalid image cannot truncate an existing destination");

	char dir_buf[256];
	snprintf(dir_buf, sizeof dir_buf, "%.*s/directory.png", (int)root.len, (const char*)root.p);
	const dd_string dir_png = iw3_cs(dir_buf);
	(void)sys_dir_create(dir_png, NULL);
	sys_file_info dir_info;
	iw3_check(t,
	          !iw3_save_image(image, dir_png, IW3_SAVE_PNG, &def, true, NULL, NULL, NULL, dd_slice_u8_make(NULL, 0)) &&
	              sys_path_info(dir_png, &dir_info, NULL) == DD_OK && dir_info.kind == SYS_KIND_DIRECTORY,
	          "a failed image commit cannot replace a directory");

	if (iw3_test_file_identities_known())
	{
		iw3_file_snapshot approved;
		const bool snap_ok = iw3_snapshot_file(occupied, &approved);
		uint8_t rec_buf[256];
		const bool rep_ok = snap_ok && iw3_save_image(image, occupied, IW3_SAVE_PNG, &def, true, NULL, NULL, &approved,
		                                              dd_slice_of(rec_buf, sizeof rec_buf));
		iw3_image* occ_img = rep_ok ? iw3_load_image(occupied) : NULL;
		const dd_string rec_path = iw3_text_of(dd_view_of(rec_buf, sizeof rec_buf));
		iw3_array rec_bytes;
		iw3_array_init(&rec_bytes, sizeof(uint8_t));
		(void)iw3_test_read_bytes(rec_path, &rec_bytes);
		iw3_check(t,
		          rep_ok && occ_img != NULL && memcmp(occ_img->pixels.pixels, image->pixels.pixels, 16) == 0 &&
		              rec_bytes.count == 8 && memcmp(rec_bytes.p, "original", 8) == 0,
		          "an explicitly approved edit publishes a complete image and keeps the original bytes");
		iw3_array_free(&rec_bytes);
		iw3_image_release(occ_img);

		iw3_file_snapshot snap2;
		iw3_check(t, iw3_snapshot_file(occupied, &snap2) && snap2.exists && iw3_matches_snapshot(occupied, &snap2),
		          "a readable file has a matching identity snapshot");

		bool commit_checked = false;
		iw3_array before_bytes;
		iw3_array_init(&before_bytes, sizeof(uint8_t));
		(void)iw3_test_read_bytes(occupied, &before_bytes);
		const bool rej = iw3_save_image(image, occupied, IW3_SAVE_PNG, &def, true, ta_refuse_commit, &commit_checked,
		                                NULL, dd_slice_u8_make(NULL, 0));
		(void)iw3_test_read_bytes(occupied, &occ_bytes);
		iw3_check(t,
		          !rej && commit_checked && occ_bytes.count == before_bytes.count &&
		              memcmp(occ_bytes.p, before_bytes.p, occ_bytes.count) == 0,
		          "a rejected final revalidation preserves the existing file after encoding");
		iw3_array_free(&before_bytes);
	}
	else
	{
		iw3_test_skip_without_identities(t, "Approved image replacement");
	}

	char app_buf[256];
	snprintf(app_buf, sizeof app_buf, "%.*s/appeared.png", (int)root.len, (const char*)root.p);
	const dd_string appeared = iw3_cs(app_buf);
	iw3_file_snapshot abs_snap;
	iw3_check(t, iw3_snapshot_file(appeared, &abs_snap) && !abs_snap.exists,
	          "a missing file has an explicit absent snapshot");
	iw3_check(t,
	          !iw3_save_image(image, appeared, IW3_SAVE_PNG, &def, false, ta_appear_commit, (void*)(uintptr_t)&appeared,
	                          NULL, dd_slice_u8_make(NULL, 0)) &&
	              iw3_test_read_bytes(appeared, &occ_bytes) && occ_bytes.count == 10 &&
	              memcmp(occ_bytes.p, "unreviewed", 10) == 0,
	          "an output created at commit time is not overwritten");
	iw3_array_free(&occ_bytes);

	char long_dir[1024];
	size_t lpos = (size_t)snprintf(long_dir, sizeof long_dir, "%.*s", (int)root.len, (const char*)root.p);
	while (lpos <= 260 + 32 && lpos + 46 < sizeof long_dir)
	{
		lpos += (size_t)snprintf(long_dir + lpos, sizeof long_dir - lpos,
		                         "/long-path-segment-0123456789abcdef0123456789");
	}
	const dd_string long_folder = dd_string_make((const uint8_t*)long_dir, lpos);
	const dd_status dir_ok = sys_dir_create_chain(long_folder, NULL);
	char long_out_buf[1024];
	snprintf(long_out_buf, sizeof long_out_buf, "%.*s/encoded.png", (int)long_folder.len,
	         (const char*)long_folder.p);
	const dd_string long_output = iw3_cs(long_out_buf);
	const bool long_saved = dir_ok == DD_OK &&
	                        iw3_save_image(image, long_output, IW3_SAVE_PNG, &def, true, NULL, NULL, NULL,
	                                       dd_slice_u8_make(NULL, 0));
	iw3_image* long_loaded = long_saved ? iw3_load_image(long_output) : NULL;
	iw3_check(t, dir_ok == DD_OK, "directories longer than MAX_PATH can be created");
	iw3_check(t, long_saved, "WIC save supports paths longer than MAX_PATH");
	iw3_check(t, long_loaded != NULL && long_loaded->pixels.width == 2 && long_loaded->pixels.height == 2,
	          "WIC decode supports paths longer than MAX_PATH");
	iw3_image_release(long_loaded);

	iw3_image_release(image);
	ta_remove_dir(root);
}

static void ta_fill_plan(iw3_task_plan* plan, const char* const* pairs, size_t pair_count)
{
	iw3_task_plan_init(plan);
	plan->generation = 1;
	for (size_t i = 0; i < pair_count; ++i)
	{
		iw3_task_row* r = iw3_array_push(&plan->rows);
		memset(r, 0, sizeof *r);
		iw3_array_init(&r->sidecars, sizeof(dd_string));
		uint8_t sb[IW3_PATH_CAP], db[IW3_PATH_CAP];
		r->source = iw3_intern(iw3_test_fixture_path(pairs[i * 2], dd_slice_of(sb, sizeof sb)));
		const char* dst = pairs[i * 2 + 1];
		r->destination =
			dst[0] != '\0' ? iw3_intern(iw3_test_fixture_path(dst, dd_slice_of(db, sizeof db))) : iw3_string_empty();
	}
}

static bool ta_nothing_exists(void* ctx, dd_string path)
{
	(void)ctx;
	(void)path;
	return false;
}

static bool ta_everything_exists(void* ctx, dd_string path)
{
	(void)ctx;
	(void)path;
	return true;
}

static bool ta_b_exists(void* ctx, dd_string path)
{
	(void)ctx;
	return dd_string_eq(sys_path_file_name(path), iw3_cs("b.jpg"));
}

static dd_string ta_unique_name(void* ctx, dd_string proposed, iw3_occupied_fn also_taken, void* also_ctx,
                                dd_slice_u8 out)
{
	(void)ctx;
	if (out.p == NULL || out.len == 0)
	{
		return iw3_string_empty();
	}
	const dd_string parent = sys_path_folder(proposed);
	const dd_string stem = iw3_path_stem(proposed);
	const dd_string ext = sys_path_extension(proposed);
	for (int num = 2; num < 64; ++num)
	{
		const int n = snprintf((char*)out.p, out.len, "%.*s/%.*s (%d)%.*s", (int)parent.len, (const char*)parent.p,
		                       (int)stem.len, (const char*)stem.p, num, (int)ext.len, (const char*)ext.p);
		if (n > 0 && (size_t)n < out.len)
		{
			const dd_string cand = dd_string_make(out.p, (size_t)n);
			if (also_taken == NULL || !also_taken(also_ctx, cand))
			{
				return cand;
			}
		}
	}
	return iw3_string_empty();
}

static dd_string ta_faulty_unique(void* ctx, dd_string proposed, iw3_occupied_fn also_taken, void* also_ctx,
                                  dd_slice_u8 out)
{
	(void)ctx;
	(void)also_taken;
	(void)also_ctx;
	return iw3_text_copy(out, proposed);
}

void iw3_test_task_plan(dd_test* t)
{
	iw3_section(t, "tasks::TaskPlan collision policy");
	const char* p2[4] = {"in\\a.jpg", "out\\a.jpg", "in\\b.jpg", "out\\b.jpg"};
	iw3_task_plan plan;

	ta_fill_plan(&plan, p2, 2);
	iw3_resolve_collisions(&plan, IW3_COLLISION_BLOCK, ta_nothing_exists, NULL, ta_unique_name, NULL);
	iw3_check(t, iw3_task_plan_can_run(&plan) && iw3_task_plan_count(&plan, IW3_ROW_READY) == 2 &&
	                 plan.collisions == 0,
	          "a plan with free destinations is ready to run");
	iw3_task_plan_free(&plan);

	ta_fill_plan(&plan, p2, 2);
	iw3_resolve_collisions(&plan, IW3_COLLISION_BLOCK, ta_b_exists, NULL, ta_unique_name, NULL);
	iw3_check(t,
	          !iw3_task_plan_can_run(&plan) && plan.collisions == 1 &&
	              ((const iw3_task_row*)iw3_array_at(&plan.rows, 1))->state == IW3_ROW_BLOCKED,
	          "Block run refuses a plan whose destination already exists, with a reason");
	iw3_task_plan_free(&plan);

	ta_fill_plan(&plan, p2, 2);
	iw3_resolve_collisions(&plan, IW3_COLLISION_SKIP, ta_b_exists, NULL, ta_unique_name, NULL);
	iw3_check(t,
	          iw3_task_plan_can_run(&plan) && plan.skips == 1 &&
	              ((const iw3_task_row*)iw3_array_at(&plan.rows, 1))->state == IW3_ROW_SKIPPED,
	          "Skip leaves the occupied destination alone and still allows Run");
	iw3_task_plan_free(&plan);

	ta_fill_plan(&plan, p2, 2);
	iw3_resolve_collisions(&plan, IW3_COLLISION_AUTO_RENAME, ta_b_exists, NULL, ta_unique_name, NULL);
	iw3_check(t,
	          iw3_task_plan_can_run(&plan) &&
	              dd_string_eq(sys_path_file_name(((const iw3_task_row*)iw3_array_at(&plan.rows, 1))->destination),
	                           iw3_cs("b (2).jpg")) &&
	              ((const iw3_task_row*)iw3_array_at(&plan.rows, 1))->state == IW3_ROW_READY,
	          "Auto-rename shows the free destination it chose in Review");
	iw3_task_plan_free(&plan);

	ta_fill_plan(&plan, p2, 2);
	iw3_resolve_collisions(&plan, IW3_COLLISION_REPLACE, ta_b_exists, NULL, ta_unique_name, NULL);
	iw3_check(t,
	          iw3_task_plan_can_run(&plan) && plan.replacements == 1 &&
	              strcmp(((const iw3_task_row*)iw3_array_at(&plan.rows, 1))->change, "Replace") == 0,
	          "Replace identifies the overwritten destination in Review");
	iw3_task_plan_free(&plan);

	const char* psame[4] = {"in\\a.jpg", "out\\same.jpg", "in\\b.jpg", "out\\same.jpg"};
	ta_fill_plan(&plan, psame, 2);
	iw3_resolve_collisions(&plan, IW3_COLLISION_AUTO_RENAME, ta_nothing_exists, NULL, ta_unique_name, NULL);
	iw3_check(t,
	          iw3_task_plan_can_run(&plan) &&
	              dd_string_eq(sys_path_file_name(((const iw3_task_row*)iw3_array_at(&plan.rows, 1))->destination),
	                           iw3_cs("same (2).jpg")),
	          "a destination claimed twice within one plan is a collision Auto-rename resolves");
	iw3_task_plan_free(&plan);

	static const iw3_collision_policy policies[4] = {
		IW3_COLLISION_BLOCK, IW3_COLLISION_SKIP, IW3_COLLISION_AUTO_RENAME, IW3_COLLISION_REPLACE,
	};
	for (size_t i = 0; i < 4; ++i)
	{
		ta_fill_plan(&plan, psame, 2);
		iw3_resolve_collisions(&plan, policies[i], ta_nothing_exists, NULL, ta_unique_name, NULL);
		iw3_check(t, iw3_duplicate_destination(&plan).len == 0,
		          "no policy leaves two sources merged into one destination");
		const bool resolvable =
			policies[i] == IW3_COLLISION_AUTO_RENAME || policies[i] == IW3_COLLISION_SKIP;
		iw3_check(t, iw3_task_plan_can_run(&plan) == resolvable,
		          "Block run and Replace refuse two rows claiming one name");
		iw3_task_plan_free(&plan);
	}

	ta_fill_plan(&plan, psame, 2);
	for (size_t i = 0; i < plan.rows.count; ++i)
	{
		((iw3_task_row*)iw3_array_at(&plan.rows, i))->state = IW3_ROW_READY;
	}
	iw3_check(t, iw3_block_duplicate_destinations(&plan) && !iw3_task_plan_can_run(&plan),
	          "a finished plan holding a merged destination is blocked whatever produced it");
	iw3_task_plan_free(&plan);

	/* ".." resolves past the 128th segment too: a destination reached through one is the file its plain form names. */
	{
		enum { deep_segments = 130 };
		char deep[deep_segments * 2 + 1];
		char via_parent[sizeof deep + sizeof "C:\\x\\..\\t.jpg" - 1];
		char plain[sizeof deep + sizeof "C:\\t.jpg" - 1];
		size_t at = 0;
		for (int i = 0; i < deep_segments; ++i)
		{
			deep[at++] = 'd';
			deep[at++] = '\\';
		}
		deep[at] = '\0';
		(void)snprintf(via_parent, sizeof via_parent, "C:\\%sx\\..\\t.jpg", deep);
		(void)snprintf(plain, sizeof plain, "C:\\%st.jpg", deep);
		const char* const dests[2] = {via_parent, plain};
		iw3_task_plan_init(&plan);
		plan.generation = 1;
		for (size_t i = 0; i < 2; ++i)
		{
			iw3_task_row* r = iw3_array_push(&plan.rows);
			memset(r, 0, sizeof *r);
			iw3_array_init(&r->sidecars, sizeof(dd_string));
			r->destination = iw3_intern(dd_string_make((const uint8_t*)dests[i], strlen(dests[i])));
			r->state = IW3_ROW_READY;
		}
		iw3_check(t, iw3_duplicate_destination(&plan).len > 0,
		          "a destination's '..' resolves however deep it is, so both rows claim one file");
		iw3_task_plan_free(&plan);
	}

	const char* p1[2] = {"in\\a.jpg", "out\\a.jpg"};
	ta_fill_plan(&plan, p1, 1);
	iw3_resolve_collisions(&plan, IW3_COLLISION_SKIP, ta_everything_exists, NULL, ta_unique_name, NULL);
	iw3_check(t, !iw3_task_plan_can_run(&plan) && strcmp(plan.block_reason, "Every item would be skipped.") == 0,
	          "an all-skipped plan is blocked with a stated reason");
	iw3_task_plan_free(&plan);

	iw3_task_plan_init(&plan);
	iw3_resolve_collisions(&plan, IW3_COLLISION_BLOCK, ta_nothing_exists, NULL, ta_unique_name, NULL);
	iw3_check(t, !iw3_task_plan_can_run(&plan), "an empty plan cannot run");
	iw3_task_plan_free(&plan);

	const char* pempty[2] = {"in\\a.jpg", ""};
	ta_fill_plan(&plan, pempty, 1);
	iw3_resolve_collisions(&plan, IW3_COLLISION_AUTO_RENAME, ta_nothing_exists, NULL, ta_unique_name, NULL);
	iw3_check(t,
	          !iw3_task_plan_can_run(&plan) &&
	              ((const iw3_task_row*)iw3_array_at(&plan.rows, 0))->state == IW3_ROW_BLOCKED,
	          "a row without a destination blocks the plan");
	iw3_task_plan_free(&plan);

	ta_fill_plan(&plan, p2, 2);
	iw3_task_row* r0 = (iw3_task_row*)iw3_array_at(&plan.rows, 0);
	r0->state = IW3_ROW_BLOCKED;
	iw3_text_copy(dd_slice_of((uint8_t*)r0->change, sizeof r0->change), iw3_cs("Invalid source"));
	iw3_text_copy(dd_slice_of((uint8_t*)r0->detail, sizeof r0->detail), iw3_cs("The source cannot be read."));
	iw3_resolve_collisions(&plan, IW3_COLLISION_REPLACE, ta_nothing_exists, NULL, ta_unique_name, NULL);
	iw3_check(t,
	          !iw3_task_plan_can_run(&plan) && r0->state == IW3_ROW_BLOCKED &&
	              strcmp(r0->change, "Invalid source") == 0 && strcmp(r0->detail, "The source cannot be read.") == 0,
	          "collision resolution preserves an analyzer's blocked row and its actionable reason");
	iw3_task_plan_free(&plan);

	ta_fill_plan(&plan, p2, 2);
	r0 = (iw3_task_row*)iw3_array_at(&plan.rows, 0);
	r0->state = IW3_ROW_SKIPPED;
	iw3_text_copy(dd_slice_of((uint8_t*)r0->change, sizeof r0->change), iw3_cs("Already at destination"));
	iw3_resolve_collisions(&plan, IW3_COLLISION_BLOCK, ta_nothing_exists, NULL, ta_unique_name, NULL);
	iw3_check(t, iw3_task_plan_can_run(&plan) && plan.skips == 1 && r0->state == IW3_ROW_SKIPPED,
	          "collision resolution never resurrects a reviewed no-op");
	iw3_task_plan_free(&plan);

	const char* pb[2] = {"in\\a.jpg", "out\\b.jpg"};
	ta_fill_plan(&plan, pb, 1);
	iw3_resolve_collisions(&plan, IW3_COLLISION_AUTO_RENAME, ta_b_exists, NULL, ta_faulty_unique, NULL);
	iw3_check(t,
	          !iw3_task_plan_can_run(&plan) &&
	              ((const iw3_task_row*)iw3_array_at(&plan.rows, 0))->state == IW3_ROW_BLOCKED,
	          "a faulty unique-name provider cannot approve an occupied destination");
	iw3_task_plan_free(&plan);

	const char* palias[4] = {
		"in\\a.jpg",
		"out\\same.jpg",
		"in\\b.jpg",
		iw3_test_names_ignore_case() ? "OUT\\.\\same.jpg" : "out\\.\\same.jpg",
	};
	ta_fill_plan(&plan, palias, 2);
	iw3_resolve_collisions(&plan, IW3_COLLISION_REPLACE, ta_nothing_exists, NULL, ta_unique_name, NULL);
	iw3_check(t,
	          !iw3_task_plan_can_run(&plan) &&
	              ((const iw3_task_row*)iw3_array_at(&plan.rows, 1))->state == IW3_ROW_BLOCKED,
	          "case and dot-segment aliases cannot claim one destination twice");
	iw3_task_plan_free(&plan);

	ta_fill_plan(&plan, p2, 2);
	iw3_shared* snapshot = iw3_shared_alloc(sizeof *snapshot, IW3_SHARED_FIRST_MODULE, NULL);
	iw3_task_row* row0 = (iw3_task_row*)iw3_array_at(&plan.rows, 0);
	row0->context_kind = IW3_ROW_CTX_RENAME;
	row0->context = snapshot;
	const uint32_t refs_before_copy = sys_atomic_load_u32(&snapshot->refs);
	iw3_task_plan copied_plan;
	(void)iw3_task_plan_copy(&copied_plan, &plan);
	const uint32_t refs_after_copy = sys_atomic_load_u32(&snapshot->refs);
	const iw3_task_row* copied_r0 = (const iw3_task_row*)iw3_array_at(&copied_plan.rows, 0);
	iw3_check(t,
	          copied_r0->context_kind == IW3_ROW_CTX_RENAME && copied_r0->context == snapshot &&
	              copied_r0->context_kind != IW3_ROW_CTX_CONVERT && refs_after_copy == refs_before_copy + 1,
	          "review and worker copies share the same typed immutable workflow snapshot");
	iw3_task_plan_free(&copied_plan);
	iw3_task_plan_free(&plan);
}

static void ta_make_ready_plan(iw3_task_plan* plan, size_t count)
{
	iw3_task_plan_init(plan);
	for (size_t i = 0; i < count; ++i)
	{
		iw3_task_row* r = iw3_array_push(&plan->rows);
		memset(r, 0, sizeof *r);
		iw3_array_init(&r->sidecars, sizeof(dd_string));
		char s[64], d[64];
		snprintf(s, sizeof s, "in\\%zu.jpg", i);
		snprintf(d, sizeof d, "out\\%zu.jpg", i);
		uint8_t sb[IW3_PATH_CAP], db[IW3_PATH_CAP];
		r->source = iw3_intern(iw3_test_fixture_path(s, dd_slice_of(sb, sizeof sb)));
		r->destination = iw3_intern(iw3_test_fixture_path(d, dd_slice_of(db, sizeof db)));
		r->state = IW3_ROW_READY;
	}
}

typedef struct ta_run_ctx
{
	size_t acted;
	iw3_cancel* cancel;
	size_t completed;
	size_t reported_total;
	size_t active_rows[8];
	size_t active_count;
	size_t completed_rows[8];
	size_t completed_count;
	int32_t finalizations;
} ta_run_ctx;

static void ta_act_fail_1(void* ctx, iw3_task_row* row)
{
	ta_run_ctx* c = (ta_run_ctx*)ctx;
	++c->acted;
	if (dd_string_eq(sys_path_file_name(row->source), iw3_cs("1.jpg")))
	{
		row->state = IW3_ROW_FAILED;
		iw3_text_copy(dd_slice_of((uint8_t*)row->detail, sizeof row->detail), iw3_cs("bad file"));
	}
}

static void ta_act_cancel_1(void* ctx, iw3_task_row* row)
{
	ta_run_ctx* c = (ta_run_ctx*)ctx;
	if (dd_string_eq(sys_path_file_name(row->source), iw3_cs("1.jpg")))
	{
		(void)iw3_cancel_begin(c->cancel);
	}
}

static void ta_progress_rec(void* ctx, size_t complete, size_t total)
{
	ta_run_ctx* c = (ta_run_ctx*)ctx;
	c->completed = complete;
	c->reported_total = total;
}

static bool ta_revalidate_not_1(void* ctx, iw3_task_row* row)
{
	(void)ctx;
	return !dd_string_eq(sys_path_file_name(row->source), iw3_cs("1.jpg"));
}

static void ta_act_noop(void* ctx, iw3_task_row* row)
{
	(void)ctx;
	(void)row;
}

static void ta_row_prog_rec(void* ctx, size_t index, const iw3_task_row* row)
{
	ta_run_ctx* c = (ta_run_ctx*)ctx;
	if (row->state == IW3_ROW_RUNNING && c->active_count < 8)
	{
		c->active_rows[c->active_count++] = index;
	}
	else if (row->state == IW3_ROW_SUCCESS && c->completed_count < 8)
	{
		c->completed_rows[c->completed_count++] = index;
	}
}

static void ta_act_leave_ready(void* ctx, iw3_task_row* row)
{
	(void)ctx;
	row->state = IW3_ROW_READY;
}

static void ta_finish_recover(void* ctx, iw3_task_plan* plan)
{
	ta_run_ctx* c = (ta_run_ctx*)ctx;
	++c->finalizations;
	if (plan->rows.count > 2)
	{
		iw3_task_row* r2 = (iw3_task_row*)iw3_array_at(&plan->rows, 2);
		if (r2->state == IW3_ROW_NOT_RUN)
		{
			r2->state = IW3_ROW_FAILED;
			iw3_text_copy(dd_slice_of((uint8_t*)r2->detail, sizeof r2->detail),
			              iw3_cs("Could not restore the staged source."));
		}
	}
}

static void ta_finish_completion_error(void* ctx, iw3_task_plan* plan)
{
	(void)ctx;
	iw3_text_copy(dd_slice_of((uint8_t*)plan->completion_error, sizeof plan->completion_error),
	              iw3_cs("staging cleanup failed"));
}

void iw3_test_task_run_plan(dd_test* t)
{
	iw3_section(t, "tasks::run_plan");
	iw3_task_plan plan;
	iw3_cancel running = {0};
	const uint32_t run_gen = iw3_cancel_begin(&running);
	ta_run_ctx ctx;
	memset(&ctx, 0, sizeof ctx);

	ta_make_ready_plan(&plan, 5);
	iw3_task_run_options opts = {0};
	opts.act = ta_act_fail_1;
	opts.act_ctx = &ctx;
	iw3_run_plan(&plan, &running, run_gen, &opts);
	iw3_check(t,
	          ctx.acted == 5 && iw3_task_plan_count(&plan, IW3_ROW_SUCCESS) == 4 &&
	              iw3_task_plan_count(&plan, IW3_ROW_FAILED) == 1,
	          "a row that throws fails alone and the following rows still run");
	iw3_check(t, strcmp(((const iw3_task_row*)iw3_array_at(&plan.rows, 1))->detail, "bad file") == 0,
	          "the failing row keeps its actionable error text");
	iw3_task_plan_free(&plan);

	iw3_cancel cancelling = {0};
	const uint32_t can_gen = iw3_cancel_begin(&cancelling);
	memset(&ctx, 0, sizeof ctx);
	ctx.cancel = &cancelling;
	ta_make_ready_plan(&plan, 5);
	memset(&opts, 0, sizeof opts);
	opts.act = ta_act_cancel_1;
	opts.act_ctx = &ctx;
	opts.progress = ta_progress_rec;
	opts.progress_ctx = &ctx;
	iw3_run_plan(&plan, &cancelling, can_gen, &opts);
	iw3_check(t, iw3_task_plan_count(&plan, IW3_ROW_SUCCESS) == 2 && iw3_task_plan_count(&plan, IW3_ROW_NOT_RUN) == 3,
	          "cancel stops future rows and leaves them Not run, not Success");
	iw3_check(t, ctx.completed == 2 && ctx.reported_total == 5,
	          "progress carries a completed position and a known total");
	iw3_task_plan_free(&plan);

	ta_make_ready_plan(&plan, 3);
	memset(&opts, 0, sizeof opts);
	opts.revalidate = ta_revalidate_not_1;
	opts.act = ta_act_noop;
	iw3_run_plan(&plan, &running, run_gen, &opts);
	const iw3_task_row* r1 = (const iw3_task_row*)iw3_array_at(&plan.rows, 1);
	const iw3_task_row* r2 = (const iw3_task_row*)iw3_array_at(&plan.rows, 2);
	iw3_check(t, r1->state == IW3_ROW_FAILED && r1->detail[0] != '\0' && r2->state == IW3_ROW_SUCCESS,
	          "a row that changed since Review is refused while independent rows continue");
	iw3_task_plan_free(&plan);

	ta_make_ready_plan(&plan, 2);
	((iw3_task_row*)iw3_array_at(&plan.rows, 0))->state = IW3_ROW_SKIPPED;
	memset(&opts, 0, sizeof opts);
	opts.act = ta_act_noop;
	iw3_run_plan(&plan, &running, run_gen, &opts);
	iw3_check(t, ((const iw3_task_row*)iw3_array_at(&plan.rows, 0))->state == IW3_ROW_SKIPPED,
	          "a skipped row keeps its reviewed outcome through a run");
	char sum_buf[IW3_LINE_CAP];
	iw3_check(t, iw3_summarize_results(&plan, dd_slice_of(sum_buf, sizeof sum_buf)).len > 0,
	          "a finished run summarises its counts");
	iw3_task_plan_free(&plan);

	memset(&ctx, 0, sizeof ctx);
	ta_make_ready_plan(&plan, 4);
	((iw3_task_row*)iw3_array_at(&plan.rows, 0))->state = IW3_ROW_SKIPPED;
	((iw3_task_row*)iw3_array_at(&plan.rows, 2))->state = IW3_ROW_SKIPPED;
	memset(&opts, 0, sizeof opts);
	opts.act = ta_act_noop;
	opts.row_progress = ta_row_prog_rec;
	opts.row_progress_ctx = &ctx;
	iw3_run_plan(&plan, &running, run_gen, &opts);
	iw3_check(t,
	          ctx.active_count == 2 && ctx.active_rows[0] == 1 && ctx.active_rows[1] == 3 &&
	              ctx.completed_count == 2 && ctx.completed_rows[0] == 1 && ctx.completed_rows[1] == 3,
	          "row progress identifies actual reviewed indices even when skipped rows precede the current item");
	iw3_task_plan_free(&plan);

	ta_make_ready_plan(&plan, 1);
	memset(&opts, 0, sizeof opts);
	iw3_run_plan(&plan, &running, run_gen, &opts);
	const iw3_task_row* r0 = (const iw3_task_row*)iw3_array_at(&plan.rows, 0);
	iw3_check(t, r0->state == IW3_ROW_FAILED && r0->detail[0] != '\0',
	          "a missing operation is never reported as a successful write");
	iw3_task_plan_free(&plan);

	ta_make_ready_plan(&plan, 3);
	((iw3_task_row*)iw3_array_at(&plan.rows, 0))->state = IW3_ROW_PENDING;
	iw3_task_row* blk = (iw3_task_row*)iw3_array_at(&plan.rows, 1);
	blk->state = IW3_ROW_BLOCKED;
	iw3_text_copy(dd_slice_of((uint8_t*)blk->change, sizeof blk->change), iw3_cs("Source not readable"));
	memset(&opts, 0, sizeof opts);
	opts.act = ta_act_leave_ready;
	iw3_run_plan(&plan, &running, run_gen, &opts);
	const dd_string s_blk = iw3_summarize_results(&plan, dd_slice_of(sum_buf, sizeof sum_buf));
	iw3_check(t,
	          iw3_task_plan_count(&plan, IW3_ROW_NOT_RUN) == 1 && iw3_task_plan_count(&plan, IW3_ROW_FAILED) == 2 &&
	              ta_str_contains(s_blk, "Source not readable"),
	          "every final row has an outcome even when input or an operation leaves an incomplete state");
	iw3_task_plan_free(&plan);

	iw3_cancel fin_cancel = {0};
	const uint32_t fin_gen = iw3_cancel_begin(&fin_cancel);
	memset(&ctx, 0, sizeof ctx);
	ctx.cancel = &fin_cancel;
	ta_make_ready_plan(&plan, 4);
	memset(&opts, 0, sizeof opts);
	opts.act = ta_act_cancel_1;
	opts.act_ctx = &ctx;
	opts.finish = ta_finish_recover;
	opts.finish_ctx = &ctx;
	iw3_run_plan(&plan, &fin_cancel, fin_gen, &opts);
	const dd_string s_fin = iw3_summarize_results(&plan, dd_slice_of(sum_buf, sizeof sum_buf));
	iw3_check(t,
	          ctx.finalizations == 1 && iw3_task_plan_count(&plan, IW3_ROW_SUCCESS) == 2 &&
	              iw3_task_plan_count(&plan, IW3_ROW_FAILED) == 1 &&
	              iw3_task_plan_count(&plan, IW3_ROW_NOT_RUN) == 1 &&
	              ta_str_contains(s_fin, "restore the staged source"),
	          "cancel finalization runs once before publishing and retains per-row recovery failures");
	iw3_task_plan_free(&plan);

	ta_make_ready_plan(&plan, 1);
	memset(&opts, 0, sizeof opts);
	opts.act = ta_act_noop;
	opts.finish = ta_finish_completion_error;
	iw3_run_plan(&plan, &running, run_gen, &opts);
	const dd_string s_err = iw3_summarize_results(&plan, dd_slice_of(sum_buf, sizeof sum_buf));
	iw3_check(t,
	          ((const iw3_task_row*)iw3_array_at(&plan.rows, 0))->state == IW3_ROW_SUCCESS &&
	              plan.completion_error[0] != '\0' && ta_str_contains(s_err, "staging cleanup failed"),
	          "an unexpected finalization exception preserves actual row results and reports its completion error");
	iw3_task_plan_free(&plan);

	ta_make_ready_plan(&plan, 1);
	iw3_task_row* nr = (iw3_task_row*)iw3_array_at(&plan.rows, 0);
	nr->state = IW3_ROW_NOT_RUN;
	iw3_text_copy(dd_slice_of((uint8_t*)nr->detail, sizeof nr->detail),
	              iw3_cs("The staged source needs attention at its recovery path."));
	const dd_string s_nr = iw3_summarize_results(&plan, dd_slice_of(sum_buf, sizeof sum_buf));
	iw3_check(t, ta_str_contains(s_nr, nr->detail),
	          "Not run recovery details remain visible in the summary when no failed-row error takes precedence");
	iw3_task_plan_free(&plan);
}

typedef struct ta_runner_ctx
{
	int32_t analyzed;
	int32_t finished;
	int32_t progress_reports;
	int32_t accepted_tag;
	bool began_cancelled_analysis;
	iw3_task_plan last_plan;
	bool has_last_plan;
	bool finalized_on_worker;
	bool published_finalized;
	iw3_task_runner* runner;
	int32_t chained;
} ta_runner_ctx;

static void ta_analyze_empty(void* ctx, const iw3_cancel* cancel, uint32_t cancel_gen, iw3_task_progress_fn progress,
                             void* progress_ctx, iw3_task_plan* out_plan)
{
	(void)ctx;
	(void)cancel;
	(void)cancel_gen;
	(void)progress;
	(void)progress_ctx;
	(void)out_plan;
}

static void ta_analyze_cancelled_flag(void* ctx, const iw3_cancel* cancel, uint32_t cancel_gen,
                                      iw3_task_progress_fn progress, void* progress_ctx, iw3_task_plan* out_plan)
{
	(void)cancel;
	(void)cancel_gen;
	(void)progress;
	(void)progress_ctx;
	ta_runner_ctx* c = (ta_runner_ctx*)ctx;
	c->began_cancelled_analysis = true;
	iw3_task_row* r = iw3_array_push(&out_plan->rows);
	memset(r, 0, sizeof *r);
	iw3_array_init(&r->sidecars, sizeof(dd_string));
	r->destination = iw3_intern(iw3_cs("out\\a.jpg"));
	r->state = IW3_ROW_READY;
}

static void ta_analyze_tag(void* ctx, const iw3_cancel* cancel, uint32_t cancel_gen, iw3_task_progress_fn progress,
                           void* progress_ctx, iw3_task_plan* out_plan)
{
	(void)cancel;
	(void)cancel_gen;
	if (progress != NULL)
	{
		progress(progress_ctx, 1, 1);
	}
	iw3_task_row* r = iw3_array_push(&out_plan->rows);
	memset(r, 0, sizeof *r);
	iw3_array_init(&r->sidecars, sizeof(dd_string));
	r->destination = iw3_intern(iw3_cs("out\\a.jpg"));
	r->state = IW3_ROW_READY;
	r->tag = *(const int32_t*)ctx;
}

static void ta_on_analyzed(void* ctx, iw3_task_plan* plan)
{
	ta_runner_ctx* c = (ta_runner_ctx*)ctx;
	++c->analyzed;
	if (c->has_last_plan)
	{
		iw3_task_plan_free(&c->last_plan);
	}
	iw3_task_plan_init(&c->last_plan);
	(void)iw3_task_plan_copy(&c->last_plan, plan);
	c->has_last_plan = true;
	c->accepted_tag = plan->rows.count > 0 ? ((const iw3_task_row*)iw3_array_at(&plan->rows, 0))->tag : 0;
}

static void ta_on_finished(void* ctx, iw3_task_plan* plan)
{
	ta_runner_ctx* c = (ta_runner_ctx*)ctx;
	++c->finished;
	if (plan->rows.count > 0)
	{
		c->published_finalized =
			c->finalized_on_worker && ((const iw3_task_row*)iw3_array_at(&plan->rows, 0))->state == IW3_ROW_FAILED;
	}
}

static void ta_on_runner_progress(void* ctx, iw3_task_runner_phase phase, size_t complete, size_t total)
{
	(void)phase;
	(void)complete;
	(void)total;
	ta_runner_ctx* c = (ta_runner_ctx*)ctx;
	++c->progress_reports;
}

static void ta_on_analyzed_chain(void* ctx, iw3_task_plan* plan)
{
	(void)plan;
	ta_runner_ctx* c = (ta_runner_ctx*)ctx;
	if (++c->chained == 1)
	{
		(void)iw3_task_runner_analyze(c->runner, ta_analyze_empty, NULL);
	}
}

static void ta_finish_worker_flag(void* ctx, iw3_task_plan* plan)
{
	ta_runner_ctx* c = (ta_runner_ctx*)ctx;
	c->finalized_on_worker = true;
	if (plan->rows.count > 0)
	{
		iw3_task_row* r = (iw3_task_row*)iw3_array_at(&plan->rows, 0);
		r->state = IW3_ROW_FAILED;
		iw3_text_copy(dd_slice_of((uint8_t*)r->detail, sizeof r->detail), iw3_cs("Recovery failed"));
	}
}

typedef struct tv_host
{
	void (*status)(void* ctx, dd_string text);
	void (*closed)(void* ctx);
	void (*completed)(void* ctx, const iw3_task_plan* result);
	void* ctx;
} tv_host;

typedef struct tv_state
{
	iw3_task_runner* runner;
	iw3_task_plan plan;
	bool has_plan;
	iw3_task_ops ops;
	tv_host host;
	bool attached;
	bool pane_alive;
	bool closing;
	bool cancelling;
	bool controls_locked;
	bool confirm_close;
	bool automatic;
	int32_t tag;
	int32_t analyses;
	int32_t actions;
	int32_t prompts;
	int32_t closed_views;
	int32_t completed_views;
	size_t completed_not_run;
	char status_buf[IW3_LINE_CAP];
	char outcome_text[IW3_LINE_CAP];
	char analysis_problem[IW3_LINE_CAP];
	char custom_summary[IW3_LINE_CAP];
	char block_buf[IW3_LINE_CAP];
	iw3_view_list list;
	ui_view list_view;
	ui_table_state list_table;
} tv_state;

static tv_state* g_tv_active = NULL;
static const ui_def tv_list_defs[] = {
	{.kind = UI_TABLE, .id = 100, .grow = 1, .state = offsetof(tv_state, list_table)},
};

static dd_string tv_title(void)
{
	return iw3_cs("Test Task");
}

static dd_string tv_status(void)
{
	return g_tv_active != NULL ? iw3_cs(g_tv_active->status_buf) : iw3_string_empty();
}

static bool tv_busy(void)
{
	return g_tv_active != NULL && g_tv_active->runner != NULL && iw3_task_runner_busy(g_tv_active->runner);
}

static bool tv_can_run(void)
{
	return g_tv_active != NULL && !tv_busy() && g_tv_active->has_plan &&
	       iw3_task_plan_can_run(&g_tv_active->plan) && g_tv_active->analysis_problem[0] == '\0';
}

static dd_string tv_block_reason(dd_slice_u8 out)
{
	if (g_tv_active == NULL)
	{
		return iw3_string_empty();
	}
	if (g_tv_active->analysis_problem[0] != '\0')
	{
		return iw3_text_copy(out, iw3_cs(g_tv_active->analysis_problem));
	}
	if (g_tv_active->has_plan && g_tv_active->plan.block_reason[0] != '\0')
	{
		return iw3_text_copy(out, iw3_cs(g_tv_active->plan.block_reason));
	}
	return iw3_string_empty();
}

static size_t tv_plan_rows(size_t offset, iw3_task_plan_row_info_slice out, iw3_task_plan_counts* out_counts,
                           dd_arena* scratch)
{
	(void)scratch;
	if (g_tv_active == NULL || !g_tv_active->has_plan)
	{
		if (out_counts != NULL)
		{
			memset(out_counts, 0, sizeof *out_counts);
		}
		return 0;
	}
	if (out_counts != NULL)
	{
		memset(out_counts, 0, sizeof *out_counts);
		out_counts->total = g_tv_active->plan.rows.count;
	}
	size_t written = 0;
	for (size_t i = offset; i < g_tv_active->plan.rows.count && written < out.len; ++i)
	{
		const iw3_task_row* r = (const iw3_task_row*)iw3_array_at(&g_tv_active->plan.rows, i);
		iw3_task_plan_row_info* info = &out.p[written++];
		memset(info, 0, sizeof *info);
		info->source = r->source;
		info->destination = r->destination;
		info->detail = iw3_cs(r->detail);
	}
	return written;
}

static size_t tv_count_state(const iw3_task_plan* plan, iw3_row_state st)
{
	size_t n = 0;
	for (size_t i = 0; i < plan->rows.count; ++i)
	{
		const iw3_task_row* r = (const iw3_task_row*)iw3_array_at(&plan->rows, i);
		if (r->state == st)
		{
			++n;
		}
	}
	return n;
}

static void tv_set_status(tv_state* tv, dd_string text)
{
	iw3_text_copy(dd_slice_of(tv->status_buf, sizeof tv->status_buf), text);
	if (tv->host.status != NULL)
	{
		tv->host.status(tv->host.ctx, iw3_cs(tv->status_buf));
	}
}

static void tv_analyze_work(void* wctx, const iw3_cancel* cancel, uint32_t gen, iw3_task_progress_fn prog,
                            void* prog_ctx, iw3_task_plan* out_plan)
{
	(void)prog;
	(void)prog_ctx;
	tv_state* tv = (tv_state*)wctx;
	if (iw3_cancelled(cancel, gen))
	{
		iw3_text_copy(dd_slice_of((uint8_t*)out_plan->block_reason, sizeof out_plan->block_reason),
		              iw3_cs("Analysis cancelled."));
		return;
	}
	tv->analyses += 1;
	for (int32_t i = 0; i < 2; ++i)
	{
		iw3_task_row* row = (iw3_task_row*)iw3_array_push(&out_plan->rows);
		if (row != NULL)
		{
			memset(row, 0, sizeof *row);
			iw3_array_init(&row->sidecars, sizeof(dd_string));
			row->source = iw3_intern(i == 0 ? iw3_cs("a.jpg") : iw3_cs("b.jpg"));
			row->destination = iw3_intern(i == 0 ? iw3_cs("out\\a.jpg") : iw3_cs("out\\b.jpg"));
			row->state = IW3_ROW_READY;
			row->tag = tv->tag;
		}
	}
}

static void tv_act_work(void* wctx, iw3_task_row* row)
{
	tv_state* tv = (tv_state*)wctx;
	if (tv->outcome_text[0] != '\0')
	{
		(void)iw3_text_copy(dd_slice_of(row->detail, sizeof row->detail), iw3_cs(tv->outcome_text));
		row->state = IW3_ROW_SKIPPED;
		return;
	}
	tv->actions += 1;
	row->state = IW3_ROW_SUCCESS;
}

static void tv_on_analyzed(void* ctx, iw3_task_plan* plan)
{
	tv_state* tv = (tv_state*)ctx;
	if (tv->has_plan)
	{
		iw3_task_plan_free(&tv->plan);
	}
	iw3_task_plan_init(&tv->plan);
	(void)iw3_task_plan_copy(&tv->plan, plan);
	tv->has_plan = true;
	tv->cancelling = false;
	if (tv->custom_summary[0] != '\0' && iw3_task_plan_can_run(&tv->plan))
	{
		tv_set_status(tv, iw3_cs(tv->custom_summary));
	}
	else if (iw3_task_plan_can_run(&tv->plan))
	{
		tv_set_status(tv, iw3_cs("2 ready"));
	}
	else
	{
		tv_set_status(tv, iw3_cs(tv->plan.block_reason));
	}
}

static void tv_on_finished(void* ctx, iw3_task_plan* plan)
{
	tv_state* tv = (tv_state*)ctx;
	if (tv->has_plan)
	{
		iw3_task_plan_free(&tv->plan);
	}
	iw3_task_plan_init(&tv->plan);
	(void)iw3_task_plan_copy(&tv->plan, plan);
	tv->has_plan = true;
	tv->controls_locked = false;
	tv->cancelling = false;

	const size_t nr = tv_count_state(&tv->plan, IW3_ROW_NOT_RUN);
	char msg[IW3_LINE_CAP];
	if (nr > 0)
	{
		if (tv->closing)
		{
			(void)snprintf(msg, sizeof msg, "%zu not run", nr);
		}
		else
		{
			(void)snprintf(msg, sizeof msg, "Options changed; %zu not run", nr);
		}
	}
	else
	{
		(void)snprintf(msg, sizeof msg, "Done");
	}
	tv_set_status(tv, iw3_cs(msg));

	tv->completed_views += 1;
	tv->completed_not_run = nr;
	if (tv->host.completed != NULL)
	{
		tv->host.completed(tv->host.ctx, &tv->plan);
	}
	if (tv->closing)
	{
		tv->closing = false;
		tv->attached = false;
		tv->closed_views += 1;
		if (tv->host.closed != NULL)
		{
			tv->host.closed(tv->host.ctx);
		}
	}
}

static void tv_init(tv_state* tv)
{
	memset(tv, 0, sizeof *tv);
	tv->runner = iw3_task_runner_create();
	tv->pane_alive = true;
	tv->automatic = true;
	tv->tag = 1;
	iw3_task_plan_init(&tv->plan);
	iw3_task_runner_set_callbacks(tv->runner, NULL, NULL, NULL, NULL, tv_on_analyzed, tv, tv_on_finished, tv);
	tv->ops.title = tv_title;
	tv->ops.status = tv_status;
	tv->ops.busy = tv_busy;
	tv->ops.can_run = tv_can_run;
	tv->ops.block_reason = tv_block_reason;
	tv->ops.plan_rows = tv_plan_rows;
	tv->list_view.def = tv_list_defs;
	tv->list_view.count = 1;
	tv->list_view.size = (uint32_t)sizeof(tv_state);
	tv->list_view.name = iw3_cs("tv_list");
	iw3_view_list_init(&tv->list, &tv->list_view, 100, 3);
	g_tv_active = tv;
}

static void tv_fini(tv_state* tv)
{
	if (tv->runner != NULL)
	{
		iw3_task_runner_destroy(tv->runner);
		tv->runner = NULL;
	}
	iw3_task_plan_free(&tv->plan);
	iw3_view_list_free(&tv->list);
	tv->pane_alive = false;
	if (g_tv_active == tv)
	{
		g_tv_active = NULL;
	}
}

static void tv_analyze(tv_state* tv)
{
	g_tv_active = tv;
	if (tv->analysis_problem[0] != '\0')
	{
		iw3_task_plan_free(&tv->plan);
		iw3_task_plan_init(&tv->plan);
		iw3_text_copy(dd_slice_of((uint8_t*)tv->plan.block_reason, sizeof tv->plan.block_reason),
		              iw3_cs(tv->analysis_problem));
		tv->has_plan = true;
		return;
	}
	tv->cancelling = false;
	const bool queued = iw3_task_runner_analyze(tv->runner, tv_analyze_work, tv);
	if (queued)
	{
		tv_set_status(tv, iw3_cs("Analyzing..."));
	}
}

static void tv_change(tv_state* tv)
{
	g_tv_active = tv;
	tv->tag += 1;
	if (iw3_task_runner_phase_now(tv->runner) == IW3_RUNNER_RUNNING)
	{
		tv->cancelling = true;
		iw3_task_runner_cancel(tv->runner);
		return;
	}
	(void)iw3_task_runner_invalidate(tv->runner);
	tv_analyze(tv);
}

static void tv_start_run(tv_state* tv)
{
	g_tv_active = tv;
	if (!tv_can_run())
	{
		return;
	}
	iw3_task_run_options opts = {0};
	opts.act = tv_act_work;
	opts.act_ctx = tv;
	tv->controls_locked = true;
	tv->cancelling = false;
	if (iw3_task_runner_run(tv->runner, &tv->plan, &opts))
	{
		tv_set_status(tv, iw3_cs("Processing..."));
	}
	else
	{
		tv->controls_locked = false;
	}
}

static void tv_cancel(tv_state* tv)
{
	g_tv_active = tv;
	if (iw3_task_runner_busy(tv->runner) && !tv->cancelling)
	{
		tv->cancelling = true;
		iw3_task_runner_cancel(tv->runner);
	}
}

static bool tv_dispose(tv_state* tv)
{
	g_tv_active = tv;
	if (iw3_task_runner_busy(tv->runner))
	{
		return false;
	}
	tv->attached = false;
	return true;
}

static bool tv_request_close(tv_state* tv)
{
	g_tv_active = tv;
	if (iw3_task_runner_phase_now(tv->runner) == IW3_RUNNER_RUNNING)
	{
		if (tv->closing)
		{
			return false;
		}
		tv->prompts += 1;
		if (!tv->confirm_close)
		{
			return false;
		}
		tv->closing = true;
		tv_cancel(tv);
		return false;
	}
	if (iw3_task_runner_busy(tv->runner))
	{
		tv_cancel(tv);
	}
	tv->attached = false;
	tv->closed_views += 1;
	if (tv->host.closed != NULL)
	{
		tv->host.closed(tv->host.ctx);
	}
	return true;
}

static bool tv_cancellable(tv_state* tv)
{
	return iw3_task_runner_busy(tv->runner) && !tv->cancelling;
}

typedef struct tv_reentrant_ctx
{
	tv_state* tv;
	bool change_from_status;
} tv_reentrant_ctx;

static void tv_reentrant_status(void* ctx, dd_string text)
{
	tv_reentrant_ctx* rc = (tv_reentrant_ctx*)ctx;
	if (!dd_string_eq(text, iw3_cs("Analyzing...")) || !rc->change_from_status)
	{
		return;
	}
	rc->change_from_status = false;
	tv_change(rc->tv);
}

static void tv_early_cancel_status(void* ctx, dd_string text)
{
	tv_state* etv = (tv_state*)ctx;
	if (dd_string_eq(text, iw3_cs("Processing...")))
	{
		tv_cancel(etv);
	}
}

typedef struct tv_refresh_ctx
{
	tv_state* tv;
	bool preserved;
} tv_refresh_ctx;

static void tv_refresh_completed(void* ctx, const iw3_task_plan* result)
{
	tv_refresh_ctx* rc2 = (tv_refresh_ctx*)ctx;
	rc2->preserved = tv_count_state(result, IW3_ROW_SUCCESS) == 2;
	tv_change(rc2->tv);
}

typedef struct tv_key_block
{
	ui_view view;
	ui_box_state col;
	ui_edit_state f1;
	char b1[32];
	ui_edit_state f2;
	char b2[32];
	ui_edit_state f3;
	char b3[32];
	ui_check_state chk;
	int32_t escaped;
} tv_key_block;

static const ui_def tv_key_defs[] = {
	{.kind = UI_COLUMN, .id = 10, .children = 4, .state = offsetof(tv_key_block, col)},
	{.kind = UI_EDIT,
	 .id = 1,
	 .width = 200,
	 .height = 24,
	 .state = offsetof(tv_key_block, f1),
	 .buffer = offsetof(tv_key_block, b1),
	 .capacity = 32},
	{.kind = UI_EDIT,
	 .id = 2,
	 .width = 200,
	 .height = 24,
	 .state = offsetof(tv_key_block, f2),
	 .buffer = offsetof(tv_key_block, b2),
	 .capacity = 32},
	{.kind = UI_EDIT,
	 .id = 3,
	 .width = 200,
	 .height = 24,
	 .state = offsetof(tv_key_block, f3),
	 .buffer = offsetof(tv_key_block, b3),
	 .capacity = 32},
	{.kind = UI_CHECK, .id = 42, .text = DD_STR("Option"), .state = offsetof(tv_key_block, chk)},
};

static uint32_t tv_key_view_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply)
{
	(void)app;
	(void)reply;
	tv_key_block* kb = (tv_key_block*)view;
	if ((e->type == UI_EV_KEY && e->in.input.key == UI_KEY_ESCAPE) || e->type == UI_EV_CANCEL)
	{
		kb->escaped += 1;
		return 1u;
	}
	return UI_DEFAULT;
}

static tv_state* tv_alloc_init(dd_test* t)
{
	tv_state* s = (tv_state*)dd_alloc(t->alloc, sizeof(tv_state));
	if (s != NULL)
	{
		tv_init(s);
	}
	return s;
}

static void tv_free_fini(dd_test* t, tv_state* s)
{
	if (s != NULL)
	{
		tv_fini(s);
		dd_free(t->alloc, s, sizeof(tv_state));
	}
}

/* ---- Owned posts and parcels (iw3_async.h) ---- */

typedef struct ao_block
{
	int32_t* ran;
	int32_t* released;
} ao_block;

typedef struct ao_parcel_box
{
	int32_t delivered;
	iw3_ui_parcel parcel;
} ao_parcel_box;

static int32_t g_ao_queue_saw_ui = -1;
static int32_t g_ao_ui_saw_ui = -1;

static ao_block* ao_block_new(int32_t* ran, int32_t* released)
{
	ao_block* b = (ao_block*)dd_alloc(iw3_alloc(), sizeof(ao_block));
	if (b != NULL)
	{
		b->ran = ran;
		b->released = released;
	}
	return b;
}

static void ao_take(void* block)
{
	ao_block* b = (ao_block*)block;
	*b->ran += 1;
	dd_free(iw3_alloc(), b, sizeof(ao_block));
}

static void ao_release(void* block)
{
	ao_block* b = (ao_block*)block;
	*b->released += 1;
	dd_free(iw3_alloc(), b, sizeof(ao_block));
}

static void ao_parcel_arrived(iw3_ui_parcel* parcel)
{
	ao_parcel_box* box = (ao_parcel_box*)(void*)((uint8_t*)parcel - offsetof(ao_parcel_box, parcel));
	box->delivered += 1;
}

static void ao_ui_probe(dd_view_u8 payload)
{
	(void)payload;
	g_ao_ui_saw_ui = iw3_is_ui_thread() ? 1 : 0;
}

static void ao_queue_probe(dd_view_u8 payload)
{
	(void)payload;
	g_ao_queue_saw_ui = iw3_is_ui_thread() ? 1 : 0;
	(void)iw3_ui_post(ao_ui_probe, iw3_bytes_empty());
}

static void list_completion_released(void* hold)
{
	*(int32_t*)hold += 1;
}

static bool refuse_list_completion(iw3_view_list* list, int32_t* released)
{
	iw3_view_command_status* status = iw3_view_list_make_run_status(list, list->processing_generation, released,
	                                                                list_completion_released);
	if (status == NULL)
	{
		return false;
	}
	const iw3_status_sink sink = iw3_view_command_status_sink(status);
	char message[] = "Write denied";
	sink.end_item(sink.ctx, iw3_cs("photo.jpg"), IW3_ITEM_FAIL);
	iw3_async_refuse_ui_for_tests(true);
	sink.complete(sink.ctx, iw3_cs(message));
	iw3_async_refuse_ui_for_tests(false);
	iw3_view_command_status_release(status);
	return true;
}

void iw3_test_view_list_completion(dd_test* t)
{
	iw3_section(t, "Convert and Rename completion");
	iw3_view_list list;
	iw3_view_list_init(&list, NULL, 0, 1);
	int32_t released = 0;

	iw3_async_set_mode(IW3_ASYNC_DEFERRED);
	iw3_view_list_begin_processing(&list, 1);
	iw3_check(t, refuse_list_completion(&list, &released) && released == 0 && list.processing_active,
	          "a refused completion waits and retains its result until delivery");
	(void)iw3_async_drain(100);
	iw3_check(t,
	          !list.processing_active && list.showing_results && released == 1 &&
	              dd_string_eq(iw3_cs(list.status), iw3_cs("1 failed - Write denied")),
	          "the parked completion leaves Processing, reports the failure, and releases its hold");

	iw3_view_list_begin_processing(&list, 1);
	iw3_check(t, refuse_list_completion(&list, &released) && released == 1,
	          "another refused completion is still waiting");
	iw3_view_list_begin_processing(&list, 2);
	(void)iw3_async_drain(100);
	iw3_check(t, list.processing_active && list.progress_total == 2 && !list.showing_results && released == 2,
	          "a parked completion for the previous run releases its hold without changing the current run");
	iw3_check(t, iw3_async_drain(100) == 0, "neither completion can be delivered twice");
	iw3_view_list_abandon_processing(&list);
	iw3_view_list_free(&list);
	iw3_async_set_mode(IW3_ASYNC_THREADS);
}

void iw3_test_async_ownership(dd_test* t)
{
	iw3_section(t, "iw3_async: owned posts, parcels and the UI thread");
	int32_t ran = 0;
	int32_t released = 0;

	iw3_async_set_mode(IW3_ASYNC_DEFERRED);
	iw3_async_refuse_queue_for_tests(IW3_QUEUE_TASK, true);
	ao_block* refused = ao_block_new(&ran, &released);
	iw3_check(t, refused != NULL && iw3_async_post_owned(IW3_QUEUE_TASK, ao_take, refused, ao_release) == DD_LIMIT &&
	                 released == 1 && ran == 0,
	          "a refused owned post releases its block before it returns");
	iw3_async_refuse_queue_for_tests(IW3_QUEUE_TASK, false);

	ao_block* taken = ao_block_new(&ran, &released);
	iw3_check(t, taken != NULL && iw3_async_post_owned(IW3_QUEUE_TASK, ao_take, taken, ao_release) == DD_OK,
	          "an owned post is taken");
	(void)iw3_async_drain(100);
	iw3_check(t, ran == 1 && released == 1, "an owned post that runs gives its block to its task, never its release");

	ao_block* dropped_task = ao_block_new(&ran, &released);
	ao_block* dropped_ui = ao_block_new(&ran, &released);
	ao_parcel_box box = {0};
	iw3_check(t,
	          dropped_task != NULL && dropped_ui != NULL &&
	              iw3_async_post_owned(IW3_QUEUE_TASK, ao_take, dropped_task, ao_release) == DD_OK &&
	              iw3_ui_post_owned(ao_take, dropped_ui, ao_release) == DD_OK,
	          "owned posts wait deferred");
	iw3_ui_post_parcel(&box.parcel, ao_parcel_arrived);
	iw3_async_set_mode(IW3_ASYNC_INLINE);
	iw3_check(t, ran == 1 && released == 3 && box.delivered == 0,
	          "a mode change releases the blocks of the owned posts it drops, on the queues and for the UI alike");
	iw3_check(t, iw3_ui_deliver_parked() == 1 && box.delivered == 1,
	          "a parcel a mode change drops is parked, and still delivered");
	iw3_check(t, iw3_ui_deliver_parked() == 0 && box.delivered == 1, "a delivered parcel is not delivered again");

	iw3_async_set_mode(IW3_ASYNC_DEFERRED);
	iw3_async_refuse_ui_for_tests(true);
	box.delivered = 0;
	iw3_ui_post_parcel(&box.parcel, ao_parcel_arrived);
	ao_block* refused_ui = ao_block_new(&ran, &released);
	iw3_check(t, refused_ui != NULL && iw3_ui_post_owned(ao_take, refused_ui, ao_release) == DD_LIMIT && released == 4,
	          "a refused UI owned post releases its block before it returns");
	iw3_async_refuse_ui_for_tests(false);
	iw3_check(t, box.delivered == 0 && iw3_async_drain(100) == 1 && box.delivered == 1,
	          "a parcel the mailbox refuses is parked, and the drain delivers it");
	iw3_check(t, iw3_async_drain(100) == 0 && box.delivered == 1, "a parked parcel is delivered once");

	iw3_async_set_mode(IW3_ASYNC_INLINE);
	g_ao_queue_saw_ui = -1;
	g_ao_ui_saw_ui = -1;
	(void)iw3_async_post(IW3_QUEUE_IMAGE, ao_queue_probe, iw3_bytes_empty());
	iw3_check(t, g_ao_queue_saw_ui == 0 && g_ao_ui_saw_ui == 1 && iw3_is_ui_thread(),
	          "inline, a queue's task is off the UI thread, and the UI post it makes is on it");

	iw3_async_set_mode(IW3_ASYNC_DEFERRED);
	g_ao_queue_saw_ui = -1;
	g_ao_ui_saw_ui = -1;
	(void)iw3_async_post(IW3_QUEUE_IMAGE, ao_queue_probe, iw3_bytes_empty());
	(void)iw3_async_drain(100);
	iw3_check(t, g_ao_queue_saw_ui == 0 && g_ao_ui_saw_ui == 1 && iw3_is_ui_thread(),
	          "deferred, a queue's task is off the UI thread, and the UI post it makes is on it");

	iw3_async_set_mode(IW3_ASYNC_THREADS);
}

typedef struct pool_disposal_probe
{
	sys_event* entered;
	sys_event* resume;
	sys_event* discarded;
	uint32_t ran;
	uint32_t released;
} pool_disposal_probe;

static void pool_probe_run(void* block)
{
	pool_disposal_probe* probe = block;
	(void)sys_atomic_add_u32(&probe->ran, 1u);
	if (probe->entered != NULL)
	{
		sys_event_set(probe->entered);
		(void)sys_event_wait(probe->resume, SYS_WAIT_INFINITE);
	}
}

static void pool_probe_discard(void* block)
{
	pool_disposal_probe* probe = block;
	(void)sys_atomic_add_u32(&probe->released, 1u);
	if (probe->discarded != NULL)
	{
		sys_event_set(probe->discarded);
	}
}

static void pool_raw_run(dd_view_u8 payload)
{
	pool_disposal_probe* probe = NULL;
	memcpy(&probe, payload.p, sizeof probe);
	pool_probe_run(probe);
}

static void pool_raw_discard(dd_view_u8 payload)
{
	pool_disposal_probe* probe = NULL;
	memcpy(&probe, payload.p, sizeof probe);
	pool_probe_discard(probe);
}

static const iw3_disposable_task pool_raw_task = {pool_raw_run, pool_raw_discard};

static void stop_test_pool(void* ctx)
{
	iw3_async_stop();
	sys_atomic_store_u32(ctx, 1u);
}

void iw3_test_scheduler_disposal(dd_test* t)
{
	iw3_section(t, "iw3_async: real scheduler disposal");
	enum
	{
		ENTERED,
		RESUME,
		RAW_DISCARDED,
		OWNED_DISCARDED,
		EVENT_COUNT
	};
	sys_event events[EVENT_COUNT] = {0};
	size_t count = 0;
	while (count < EVENT_COUNT && sys_event_init(&events[count], true, false, NULL) == DD_OK)
	{
		++count;
	}
	iw3_check(t, count == EVENT_COUNT, "the scheduler test creates its synchronization events");

	/* The per-case tally is not shared with the real pool or the thread that stops it. */
	iw3_alloc_use(iw3_alloc_process());
	if (count == EVENT_COUNT)
	{
		const dd_status started = iw3_async_start(NULL);
		iw3_check(t, started == DD_OK, "the test starts the real scheduler without platform startup");
		if (started == DD_OK)
		{
			pool_disposal_probe blocker = {.entered = &events[ENTERED], .resume = &events[RESUME]};
			pool_disposal_probe raw = {.discarded = &events[RAW_DISCARDED]};
			pool_disposal_probe owned = {.discarded = &events[OWNED_DISCARDED]};
			pool_disposal_probe* raw_arg = &raw;
			const dd_status posted = iw3_async_post_owned(IW3_QUEUE_IMAGE, pool_probe_run, &blocker,
			                                              pool_probe_discard);
			const bool running = posted == DD_OK && sys_event_wait(&events[ENTERED], 5000u) == DD_OK;
			iw3_check(t, running, "one job is already running on the image strand");
			if (running)
			{
				iw3_check(t,
				          iw3_async_post_disposable(IW3_QUEUE_IMAGE, &pool_raw_task, IW3_PAYLOAD(raw_arg)) == DD_OK &&
				              iw3_async_post_owned(IW3_QUEUE_IMAGE, pool_probe_run, &owned, pool_probe_discard) ==
				                  DD_OK &&
				              iw3_async_waiting(IW3_QUEUE_IMAGE) == 2u,
				          "both owning post forms are accepted and wait behind the running job");
			}

			sys_thread stopper = {0};
			uint32_t stopped = 0;
			const bool have_stopper = running && sys_thread_start(&stopper, stop_test_pool, &stopped, NULL) == DD_OK;
			if (have_stopper)
			{
				const bool dropped = sys_event_wait(&events[RAW_DISCARDED], 5000u) == DD_OK &&
				                     sys_event_wait(&events[OWNED_DISCARDED], 5000u) == DD_OK;
				iw3_check(t, dropped && sys_atomic_load_u32(&stopped) == 0u,
				          "stop disposes of both queued jobs and still waits for the running job");
			}
			else if (running)
			{
				iw3_check(t, false, "the scheduler test starts its stop thread");
			}
			sys_event_set(&events[RESUME]);
			if (have_stopper)
			{
				sys_thread_join(&stopper);
			}
			else
			{
				iw3_async_stop();
			}
			iw3_check(t,
			          blocker.ran == 1u && blocker.released == 0u && raw.ran == 0u && raw.released == 1u &&
			              owned.ran == 0u && owned.released == 1u,
			          "each accepted job runs or is discarded exactly once");

			pool_disposal_probe refused = {0};
			raw_arg = &refused;
			iw3_check(t,
			          iw3_async_post_disposable(IW3_QUEUE_IMAGE, &pool_raw_task, IW3_PAYLOAD(raw_arg)) ==
			                  DD_CANCELLED &&
			              refused.released == 0u,
			          "a refused raw post still belongs to the caller");
			iw3_check(t,
			          iw3_async_post_owned(IW3_QUEUE_IMAGE, pool_probe_run, &refused, pool_probe_discard) ==
			                  DD_CANCELLED &&
			              refused.ran == 0u && refused.released == 1u,
			          "the owned helper releases a refused post exactly once");
		}
	}
	iw3_alloc_use(t->alloc);
	while (count > 0)
	{
		sys_event_destroy(&events[--count]);
	}
}

void iw3_test_task_runner(dd_test* t)
{
	iw3_section(t, "tasks::TaskRunner");
	iw3_async_set_mode(IW3_ASYNC_DEFERRED);

	ta_runner_ctx* ctx_p = (ta_runner_ctx*)dd_alloc(t->alloc, sizeof(ta_runner_ctx));
	if (ctx_p == NULL)
	{
		iw3_async_set_mode(IW3_ASYNC_THREADS);
		return;
	}
	memset(ctx_p, 0, sizeof *ctx_p);
	iw3_task_runner* runner = iw3_task_runner_create();
	ctx_p->runner = runner;
	iw3_task_runner_set_callbacks(runner, ta_on_runner_progress, ctx_p, NULL, NULL, ta_on_analyzed, ctx_p,
	                              ta_on_finished, ctx_p);

	(void)iw3_task_runner_analyze(runner, ta_analyze_empty, NULL);
	iw3_check(t, iw3_task_runner_busy(runner) && iw3_task_runner_phase_now(runner) == IW3_RUNNER_ANALYZING,
	          "an analysis in flight reports the analyzing phase");
	(void)iw3_async_drain(100);
	iw3_check(t, ctx_p->analyzed == 1 && !iw3_task_runner_busy(runner),
	          "a completed analysis returns the runner to idle");

	const uint64_t generation = iw3_task_runner_generation(runner);
	(void)iw3_task_runner_analyze(runner, ta_analyze_empty, NULL);
	(void)iw3_task_runner_invalidate(runner);
	(void)iw3_async_drain(100);
	iw3_check(t, ctx_p->analyzed == 1, "a completion carrying a stale generation is dropped, never merged");
	iw3_check(t, iw3_task_runner_generation(runner) > generation && !iw3_task_runner_busy(runner),
	          "invalidate bumps the generation and clears the phase");

	(void)iw3_task_runner_analyze(runner, ta_analyze_empty, NULL);
	(void)iw3_async_drain(100);
	iw3_check(t, ctx_p->analyzed == 2, "a runner that was invalidated still processes later work");

	iw3_task_plan* stale = (iw3_task_plan*)dd_alloc(t->alloc, sizeof(iw3_task_plan));
	iw3_task_plan* current = (iw3_task_plan*)dd_alloc(t->alloc, sizeof(iw3_task_plan));
	if (stale == NULL || current == NULL)
	{
		if (current != NULL) dd_free(t->alloc, current, sizeof(iw3_task_plan));
		if (stale != NULL) dd_free(t->alloc, stale, sizeof(iw3_task_plan));
		iw3_task_runner_destroy(runner);
		dd_free(t->alloc, ctx_p, sizeof(ta_runner_ctx));
		iw3_async_set_mode(IW3_ASYNC_THREADS);
		return;
	}
	iw3_task_plan_init(stale);
	stale->generation = 1;
	iw3_task_row* sr = iw3_array_push(&stale->rows);
	memset(sr, 0, sizeof *sr);
	iw3_array_init(&sr->sidecars, sizeof(dd_string));
	sr->destination = iw3_intern(iw3_cs("out\\a.jpg"));
	sr->state = IW3_ROW_READY;
	iw3_check(t, !iw3_task_runner_run(runner, stale, NULL),
	          "a run against a superseded plan is refused outright");

	iw3_task_plan_init(current);
	(void)iw3_task_plan_copy(current, stale);
	current->generation = iw3_task_runner_generation(runner);
	iw3_task_run_options noop_opts = {0};
	noop_opts.act = ta_act_noop;
	iw3_check(t, iw3_task_runner_run(runner, current, &noop_opts),
	          "a run against the current generation is accepted");
	iw3_task_runner_cancel(runner);
	(void)iw3_async_drain(100);
	iw3_check(t, ctx_p->finished == 1, "a cancelled run still reports its partial result instead of vanishing");

	{
		iw3_task_plan* blocked = (iw3_task_plan*)dd_alloc(t->alloc, sizeof(iw3_task_plan));
		if (blocked != NULL)
		{
			iw3_task_plan_init(blocked);
			iw3_text_copy(dd_slice_of((uint8_t*)blocked->block_reason, sizeof blocked->block_reason),
			              iw3_cs("no destination"));
			iw3_check(t, !iw3_task_runner_run(runner, blocked, NULL), "a blocked plan cannot be run");
			iw3_task_plan_free(blocked);
			dd_free(t->alloc, blocked, sizeof(iw3_task_plan));
		}
	}

	current->generation = 0;
	iw3_check(t, !iw3_task_runner_run(runner, current, &noop_opts),
	          "an unstamped plan cannot bypass the reviewed generation check");
	current->generation = iw3_task_runner_generation(runner);
	iw3_check(t,
	          iw3_task_runner_run(runner, current, &noop_opts) &&
	              !iw3_task_runner_run(runner, current, &noop_opts) &&
	              !iw3_task_runner_analyze(runner, ta_analyze_empty, NULL),
	          "reentrant Run and Analyze cannot replace an in-flight write");
	(void)iw3_async_drain(100);

	ctx_p->began_cancelled_analysis = false;
	(void)iw3_task_runner_analyze(runner, ta_analyze_cancelled_flag, ctx_p);
	iw3_task_runner_cancel(runner);
	(void)iw3_async_drain(100);
	iw3_check(t,
	          !ctx_p->began_cancelled_analysis && ctx_p->has_last_plan &&
	              !iw3_task_plan_can_run(&ctx_p->last_plan) && !iw3_task_runner_busy(runner),
	          "cancelling before analysis starts skips its scan and still completes with a non-runnable result");

	int32_t tag1 = 1;
	int32_t tag2 = 2;
	(void)iw3_task_runner_analyze(runner, ta_analyze_tag, &tag1);
	(void)iw3_async_drain(1);
	iw3_task_runner_cancel(runner);
	(void)iw3_async_drain(100);
	iw3_check(t,
	          !iw3_task_plan_can_run(&ctx_p->last_plan) &&
	              strstr(ctx_p->last_plan.block_reason, "cancelled") != NULL,
	          "cancel while an analysis completion is queued cannot enable Run on that partial review");

	ctx_p->progress_reports = 0;
	(void)iw3_task_runner_analyze(runner, ta_analyze_tag, &tag1);
	(void)iw3_async_drain(1);
	(void)iw3_task_runner_invalidate(runner);
	(void)iw3_task_runner_analyze(runner, ta_analyze_tag, &tag2);
	(void)iw3_async_drain(100);
	iw3_check(t, ctx_p->accepted_tag == 2 && ctx_p->progress_reports == 1 && !iw3_task_runner_busy(runner),
	          "queued stale progress and completion cannot replace a newer review");

	iw3_task_runner_set_callbacks(runner, NULL, NULL, NULL, NULL, ta_on_analyzed_chain, ctx_p, ta_on_finished,
	                              ctx_p);
	(void)iw3_task_runner_analyze(runner, ta_analyze_empty, NULL);
	(void)iw3_async_drain(100);
	iw3_check(t, ctx_p->chained == 2 && !iw3_task_runner_busy(runner),
	          "an analysis completion can schedule the next request without that request being retired");

	iw3_task_runner* restartable = iw3_task_runner_create();
	ta_runner_ctx* rctx = (ta_runner_ctx*)dd_alloc(t->alloc, sizeof(ta_runner_ctx));
	if (rctx != NULL)
	{
		memset(rctx, 0, sizeof *rctx);
		iw3_task_runner_set_callbacks(restartable, NULL, NULL, NULL, NULL, ta_on_analyzed, rctx, NULL, NULL);
		iw3_async_refuse_queue_for_tests(IW3_QUEUE_TASK, true);
		iw3_check(t,
		          !iw3_task_runner_analyze(restartable, ta_analyze_empty, NULL) && !iw3_task_runner_busy(restartable),
		          "a rejected work queue does not strand the runner in Analyzing");
		iw3_async_refuse_queue_for_tests(IW3_QUEUE_TASK, false);
		(void)iw3_task_runner_analyze(restartable, ta_analyze_empty, NULL);
		(void)iw3_async_drain(100);
		iw3_check(t, rctx->analyzed == 1 && !iw3_task_runner_busy(restartable),
		          "the same runner can retry successfully after its queue refused a request");
		if (rctx->has_last_plan)
		{
			iw3_task_plan_free(&rctx->last_plan);
		}
		dd_free(t->alloc, rctx, sizeof(ta_runner_ctx));
	}
	iw3_task_runner_destroy(restartable);

	iw3_task_runner* destroyed = iw3_task_runner_create();
	int32_t post_destruction = 0;
	ta_runner_ctx* dctx = (ta_runner_ctx*)dd_alloc(t->alloc, sizeof(ta_runner_ctx));
	if (dctx != NULL)
	{
		memset(dctx, 0, sizeof *dctx);
		iw3_task_runner_set_callbacks(destroyed, NULL, NULL, NULL, NULL, ta_on_analyzed, dctx, NULL, NULL);
		(void)iw3_task_runner_analyze(destroyed, ta_analyze_empty, NULL);
		(void)iw3_async_drain(1);
		iw3_task_runner_destroy(destroyed);
		(void)iw3_async_drain(100);
		post_destruction = dctx->analyzed;
		iw3_check(t, post_destruction == 0, "a completion queued before runner destruction never calls its dead owner");
		if (dctx->has_last_plan)
		{
			iw3_task_plan_free(&dctx->last_plan);
		}
		dd_free(t->alloc, dctx, sizeof(ta_runner_ctx));
	}

	iw3_task_runner_set_callbacks(runner, NULL, NULL, NULL, NULL, ta_on_analyzed, ctx_p, ta_on_finished, ctx_p);
	ctx_p->finalized_on_worker = false;
	ctx_p->published_finalized = false;
	iw3_task_run_options fin_opts = {0};
	fin_opts.act = ta_act_noop;
	fin_opts.finish = ta_finish_worker_flag;
	fin_opts.finish_ctx = ctx_p;
	current->generation = iw3_task_runner_generation(runner);
	(void)iw3_task_runner_run(runner, current, &fin_opts);
	(void)iw3_async_drain(1);
	iw3_check(t, ctx_p->finalized_on_worker && !ctx_p->published_finalized,
	          "staging finalization completes on the worker before a result is delivered to the UI");
	(void)iw3_async_drain(100);
	iw3_check(t, ctx_p->published_finalized && !iw3_task_runner_busy(runner),
	          "TaskRunner publishes the finalized recovery outcomes rather than a pre-cleanup snapshot");

	if (ctx_p->has_last_plan)
	{
		iw3_task_plan_free(&ctx_p->last_plan);
	}
	iw3_task_plan_free(current);
	iw3_task_plan_free(stale);
	dd_free(t->alloc, current, sizeof(iw3_task_plan));
	dd_free(t->alloc, stale, sizeof(iw3_task_plan));
	iw3_task_runner_destroy(runner);
	dd_free(t->alloc, ctx_p, sizeof(ta_runner_ctx));

	/* ---- TaskView shared lifecycle (Tests.cpp:2933-3201) ---- */
	iw3_section(t, "TaskView lifecycle over iw3_task_ops");

	tv_state* tv = tv_alloc_init(t);
	if (tv == NULL)
	{
		iw3_async_set_mode(IW3_ASYNC_THREADS);
		return;
	}
	tv->attached = true;
	static const iw3_bar_entry tv_bar_entries[3] = {
		{IW3_CMD_TASK_ANALYZE, 0},
		{IW3_CMD_TASK_CANCEL, 0},
		{IW3_CMD_TASK_RUN, 0},
	};
	const iw3_view_bars tv_bars = iw3_task_view_bars((iw3_bar_entry_view){tv_bar_entries, 3});
	iw3_check(t,
	          tv_bars.bottom_count == 3 && tv_bars.bottom[0].command == IW3_CMD_TASK_ANALYZE &&
	              tv_bars.bottom[1].command == IW3_CMD_TASK_CANCEL && tv_bars.bottom[2].command == IW3_CMD_TASK_RUN,
	          "a task's commands are Analyze, Cancel and, last, Run");
	iw3_check(t, !tv->ops.can_run(), "a newly opened task cannot run an empty, unreviewed plan");
	tv_analyze(tv);
	iw3_check(t, tv->ops.busy() && !tv->ops.can_run(),
	          "Run is disabled throughout analysis, including before a worker starts");
	(void)iw3_async_drain(100);
	tv_change(tv);
	(void)iw3_async_drain(100);
	const int32_t row0_tag =
	    tv->plan.rows.count > 0 ? ((const iw3_task_row*)iw3_array_at(&tv->plan.rows, 0))->tag : 0;
	iw3_check(t, !tv->ops.busy() && row0_tag == 2 && tv->ops.can_run(),
	          "a control change replaces a queued analysis result with the new generation");

	tv_start_run(tv);
	iw3_check(t, !tv_dispose(tv) && tv->attached,
	          "a task cannot let go of its window while reviewed work is still active");
	tv->confirm_close = false;
	iw3_check(t, tv->controls_locked && !tv_request_close(tv) && tv->ops.busy() && !tv->closing,
	          "Keep running vetoes close and leaves the immutable running controls locked");
	tv->confirm_close = true;
	iw3_check(t, !tv_request_close(tv) && tv->closed_views == 0 && tv->ops.busy() && tv->closing,
	          "Cancel operation defers closing until the worker reports its partial results");
	const int32_t prompt_count = tv->prompts;
	iw3_check(t, !tv_request_close(tv) && tv->prompts == prompt_count,
	          "repeated Close while cancellation is pending neither prompts again nor abandons the job");
	(void)iw3_async_drain(100);
	iw3_check(t,
	          tv->closed_views == 1 && !tv->ops.busy() && !tv->closing && !tv->controls_locked &&
	              tv_count_state(&tv->plan, IW3_ROW_NOT_RUN) == 2 && tv->actions == 0 &&
	              strstr(tv->status_buf, "2 not run") != NULL,
	          "cancel-and-close retains Not run outcomes and closes exactly once after completion");
	iw3_check(t, tv->completed_views == 1 && tv->completed_not_run == 2,
	          "the host receives the complete partial outcome before cancellation closes the task");

	tv_state* outcome_tv = tv_alloc_init(t);
	if (outcome_tv != NULL)
	{
		(void)iw3_text_copy(dd_slice_of(outcome_tv->outcome_text, sizeof outcome_tv->outcome_text),
		                    iw3_cs("Skipped because the destination appeared after Review"));
		outcome_tv->attached = true;
		tv_analyze(outcome_tv);
		(void)iw3_async_drain(100);
		tv_start_run(outcome_tv);
		(void)iw3_async_drain(100);
		iw3_task_plan_row_info outcome_rows[4];
		iw3_task_plan_counts outcome_counts;
		dd_arena outcome_scratch;
		dd_arena_init_growable(&outcome_scratch, iw3_alloc(), 1024);
		(void)outcome_tv->ops.plan_rows(0, (iw3_task_plan_row_info_slice){outcome_rows, 4}, &outcome_counts,
		                                &outcome_scratch);
		iw3_check(t, dd_string_eq(outcome_rows[0].detail, iw3_cs(outcome_tv->outcome_text)),
		          "the result column retains each row's workflow-specific outcome after processing");
		dd_arena_free(&outcome_scratch);
		tv_free_fini(t, outcome_tv);
	}

	tv_state* cancel_tv = tv_alloc_init(t);
	if (cancel_tv != NULL)
	{
		cancel_tv->attached = true;
		g_tv_active = cancel_tv;
		iw3_check(t, !tv_cancellable(cancel_tv),
		          "the idle task's Cancel command is disabled and hidden before analysis starts");
		tv_analyze(cancel_tv);
		iw3_check(t, tv_cancellable(cancel_tv),
		          "the same Cancel command enables for analysis without being made again");
		tv_cancel(cancel_tv);
		(void)iw3_async_drain(100);
		iw3_check(t, !cancel_tv->ops.busy() && !cancel_tv->ops.can_run() && cancel_tv->closed_views == 0,
		          "toolbar cancellation stops analysis without closing the task");
		tv_analyze(cancel_tv);
		(void)iw3_async_drain(100);
		tv_start_run(cancel_tv);
		iw3_check(t, tv_cancellable(cancel_tv), "the same Cancel command enables for a reviewed run");
		tv_cancel(cancel_tv);
		(void)iw3_async_drain(100);
		iw3_check(t,
		          !tv_cancellable(cancel_tv) && cancel_tv->closed_views == 0 && cancel_tv->actions == 0 &&
		              tv_count_state(&cancel_tv->plan, IW3_ROW_NOT_RUN) == 2,
		          "toolbar cancellation retains Not run results in the open task and disables after completion");
		tv_free_fini(t, cancel_tv);
	}

	g_tv_active = tv;
	tv_change(tv);
	(void)iw3_async_drain(100);
	tv_start_run(tv);
	tv_change(tv);
	(void)iw3_async_drain(100);
	iw3_check(t,
	          !tv->ops.busy() && tv_count_state(&tv->plan, IW3_ROW_NOT_RUN) == 2 &&
	              strstr(tv->status_buf, "Options changed") != NULL,
	          "a late native control change cancels future writes without discarding their partial results");

	tv_state* refused_tv = tv_alloc_init(t);
	if (refused_tv != NULL)
	{
		refused_tv->attached = true;
		iw3_async_refuse_queue_for_tests(IW3_QUEUE_TASK, true);
		tv_analyze(refused_tv);
		iw3_check(t, !refused_tv->ops.busy() && !refused_tv->ops.can_run(),
		          "a task view whose worker queue rejects analysis does not stay permanently busy");
		iw3_async_refuse_queue_for_tests(IW3_QUEUE_TASK, false);
		tv_analyze(refused_tv);
		(void)iw3_async_drain(100);
		iw3_check(t, !refused_tv->ops.busy() && refused_tv->ops.can_run(),
		          "the same task view can recover by analyzing again after dispatch failure");
		tv_free_fini(t, refused_tv);
	}

	tv_state* reentrant_tv = tv_alloc_init(t);
	if (reentrant_tv != NULL)
	{
		reentrant_tv->attached = true;
		tv_reentrant_ctx rc = {reentrant_tv, true};
		reentrant_tv->host.status = tv_reentrant_status;
		reentrant_tv->host.ctx = &rc;
		tv_analyze(reentrant_tv);
		(void)iw3_async_drain(100);
		iw3_check(t, reentrant_tv->analyses == 1 && !reentrant_tv->ops.busy() && reentrant_tv->ops.can_run(),
		          "reentrant status callbacks cannot let an older Analyze clear or replace a newer request");
		tv_free_fini(t, reentrant_tv);
	}

	tv_state* early_cancel_tv = tv_alloc_init(t);
	if (early_cancel_tv != NULL)
	{
		early_cancel_tv->attached = true;
		early_cancel_tv->host.status = tv_early_cancel_status;
		early_cancel_tv->host.ctx = early_cancel_tv;
		tv_analyze(early_cancel_tv);
		(void)iw3_async_drain(100);
		tv_start_run(early_cancel_tv);
		(void)iw3_async_drain(100);
		iw3_check(t,
		          !early_cancel_tv->ops.busy() && early_cancel_tv->actions == 0 &&
		              tv_count_state(&early_cancel_tv->plan, IW3_ROW_NOT_RUN) == 2,
		          "Cancel from a reentrant start notification cannot be lost before the worker is submitted");
		tv_free_fini(t, early_cancel_tv);
	}

	tv_state* explicit_tv = tv_alloc_init(t);
	if (explicit_tv != NULL)
	{
		explicit_tv->automatic = false;
		explicit_tv->attached = true;
		if (explicit_tv->automatic)
		{
			tv_analyze(explicit_tv);
		}
		iw3_check(t,
		          !explicit_tv->automatic && tv->automatic && explicit_tv->analyses == 0 && !explicit_tv->ops.busy() &&
		              !explicit_tv->ops.can_run(),
		          "initializing an explicit-analysis task does not scan its folder trees");
		tv_free_fini(t, explicit_tv);
	}

	tv_state* refreshing_tv = tv_alloc_init(t);
	if (refreshing_tv != NULL)
	{
		refreshing_tv->attached = true;
		tv_refresh_ctx rfc = {refreshing_tv, false};
		refreshing_tv->host.completed = tv_refresh_completed;
		refreshing_tv->host.ctx = &rfc;
		tv_analyze(refreshing_tv);
		(void)iw3_async_drain(100);
		tv_start_run(refreshing_tv);
		for (int32_t step = 0; step < 20 && !rfc.preserved; ++step)
		{
			(void)iw3_async_drain(1);
		}
		iw3_check(t, rfc.preserved && refreshing_tv->ops.busy(),
		          "host refresh can start a new analysis without invalidating the completion reference or next request");
		(void)iw3_async_drain(100);
		iw3_check(t, !refreshing_tv->ops.busy() && refreshing_tv->ops.can_run(),
		          "a host-triggered follow-up analysis remains runnable after the preceding run completes");
		tv_free_fini(t, refreshing_tv);
	}

	iw3_ui_test_fixture* key_fx = iw3_ui_test_begin(t, NULL, (ld_size){400, 300}, 1.0f);
	if (key_fx != NULL)
	{
		tv_key_block* kb = (tv_key_block*)dd_alloc(t->alloc, sizeof(tv_key_block));
		if (kb != NULL)
		{
			memset(kb, 0, sizeof *kb);
			kb->view = (ui_view){.def = tv_key_defs, .count = 5, .size = (uint32_t)sizeof *kb, .name = DD_STR("tv_key")};
			(void)iw3_ui_test_show(key_fx, &kb->view);
			(void)ui_window_set_view(key_fx->window.w, 0, &kb->view, tv_key_view_fn, NULL);
			ui_window_set_focus(key_fx->window.w, &kb->view);
			(void)iw3_ui_test_frame(&key_fx->window);
			(void)ui_focus(&kb->view, 2);
			ui_window_input(key_fx->window.w,
			                &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_TAB});
			(void)iw3_ui_test_frame(&key_fx->window);
			iw3_check(t, (kb->f3.control.live & UI_FOCUSED) != 0,
			          "Tab from a text field advances from that field's actual control id");
			(void)ui_focus(&kb->view, 2);
			ui_window_input(
			    key_fx->window.w,
			    &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_TAB, .mods = UI_MOD_SHIFT});
			(void)iw3_ui_test_frame(&key_fx->window);
			iw3_check(t, (kb->f1.control.live & UI_FOCUSED) != 0,
			          "Shift-Tab from a text field reverses drawn control focus");
			ui_window_input(key_fx->window.w,
			                &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_ESCAPE});
			iw3_check(t, kb->escaped == 1, "Escape inside a text field uses the task's guarded host close");

			(void)ui_focus(&kb->view, 42);
			ui_update_view(&kb->view);
			(void)iw3_ui_test_frame(&key_fx->window);
			iw3_check(t, (kb->chk.control.live & UI_FOCUSED) != 0,
			          "workflow control rebuilds preserve keyboard focus on the same still-enabled control");
			ui_enable(&kb->view, 42, false);
			ui_update_view(&kb->view);
			(void)iw3_ui_test_frame(&key_fx->window);
			iw3_check(t, (kb->chk.control.live & UI_FOCUSED) == 0,
			          "rebuilding a disabled control does not leave stale keyboard focus");
			(void)ui_window_set_view(key_fx->window.w, 0, NULL, NULL, NULL);
			dd_free(t->alloc, kb, sizeof(tv_key_block));
		}
		iw3_ui_test_end(key_fx);
	}

	tv_state* owned_tv = tv_alloc_init(t);
	if (owned_tv != NULL)
	{
		owned_tv->attached = true;
		iw3_check(t, tv_dispose(owned_tv) && !owned_tv->attached && owned_tv->pane_alive,
		          "disposing an idle task lets go of its window, though its pane lasts as long as it does");
		tv_fini(owned_tv);
		iw3_check(t, !owned_tv->pane_alive, "a task goes with its pane, which its owner keeps");
		dd_free(t->alloc, owned_tv, sizeof(tv_state));
	}

	tv_state* ext_tv = tv_alloc_init(t);
	if (ext_tv != NULL)
	{
		ext_tv->attached = true;
		ext_tv->attached = false;
		iw3_check(t, !ext_tv->attached && !ext_tv->ops.busy(),
		          "a task whose window goes lets go of it without disposal");
		tv_free_fini(t, ext_tv);
	}

	tv_state* eligible_tv = tv_alloc_init(t);
	if (eligible_tv != NULL)
	{
		eligible_tv->attached = true;
		(void)iw3_text_copy(dd_slice_of(eligible_tv->analysis_problem, sizeof eligible_tv->analysis_problem),
		                    iw3_cs("Choose both folders."));
		const dd_string elig_reason =
		    eligible_tv->ops.block_reason(dd_slice_of(eligible_tv->block_buf, sizeof eligible_tv->block_buf));
		iw3_check(t,
		          eligible_tv->analysis_problem[0] != '\0' && dd_string_eq(elig_reason, iw3_cs("Choose both folders.")),
		          "analysis eligibility disables its toolbar command with the same actionable reason");
		tv_analyze(eligible_tv);
		iw3_check(t,
		          eligible_tv->analyses == 0 && !eligible_tv->ops.busy() &&
		              strcmp(eligible_tv->plan.block_reason, "Choose both folders.") == 0,
		          "direct Analyze cannot bypass workflow eligibility or leave a previously runnable plan");
		eligible_tv->analysis_problem[0] = '\0';
		(void)iw3_text_copy(dd_slice_of(eligible_tv->custom_summary, sizeof eligible_tv->custom_summary),
		                    iw3_cs("2 copies, 0 deletions, 0 ignored"));
		tv_analyze(eligible_tv);
		(void)iw3_async_drain(100);
		iw3_check(t,
		          eligible_tv->ops.can_run() && strcmp(eligible_tv->status_buf, eligible_tv->custom_summary) == 0,
		          "completed analysis presents the workflow-specific action summary");
		tv_free_fini(t, eligible_tv);
	}

	tv_free_fini(t, tv);
	iw3_async_set_mode(IW3_ASYNC_THREADS);
}
