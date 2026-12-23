// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: ImageWalker 3.0's own tools over the window (Agent.cpp): navigate, select, task_state and task_set.
// The host (libdesktop/ui/agent.h) answers what any window answers - ui_state, ui_controls, ui_act, ui_input,
// command_list, command_run, dialog_respond, menu_respond and screenshot.

#include "app_mcp.h"

#include "app.h"
#include "app_commands.h"
#include "app_dialogs.h"
#include "app_internal.h"
#include "app_theme.h"
#include "app_toolbar.h"
#include "av_player.h"
#include "files.h"
#include "libdesktop/draw/surface.h"
#include "libdesktop/platform/app.h"
#include "libdesktop/platform/window.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/info.h"
#include "libdesktop/sys/listing.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/text/compare.h"
#include "libdesktop/text/json.h"
#include "libdesktop/text/number.h"
#include "libdesktop/text/strings.h"
#include "libdesktop/text/wildcard.h"
#include "libdesktop/ui/snapshot.h"
#include "libdesktop/ui/window.h"
#include "model.h"
#include "model_display.h"
#include "model_items.h"
#include "ui_view.h"
#include "view_folder_tree.h"
#include "view_items.h"
#include "view_media.h"
#include "view_mode_bar.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

enum
{
	IW3_SETTLED_QUIET_MS = 200,
	IW3_CAUGHT_UP_QUIET_MS = 50,
	IW3_CAUGHT_UP_TIMEOUT_MS = 5000
};

static bool parse_two_doubles(dd_string text, double* out_x, double* out_y)
{
	size_t i = 0;
	while (i < text.len && (text.p[i] == ' ' || text.p[i] == '\t'))
	{
		++i;
	}
	const size_t x_start = i;
	while (i < text.len && text.p[i] != ' ' && text.p[i] != '\t')
	{
		++i;
	}
	if (i == x_start)
	{
		return false;
	}
	const dd_string x_tok = dd_string_make(text.p + x_start, i - x_start);
	while (i < text.len && (text.p[i] == ' ' || text.p[i] == '\t'))
	{
		++i;
	}
	const size_t y_start = i;
	while (i < text.len && text.p[i] != ' ' && text.p[i] != '\t')
	{
		++i;
	}
	if (i == y_start)
	{
		return false;
	}
	const dd_string y_tok = dd_string_make(text.p + y_start, i - y_start);
	double fx = 0.0;
	double fy = 0.0;
	if (!txt_number_parse_double(x_tok, &fx) || !txt_number_parse_double(y_tok, &fy))
	{
		return false;
	}
	*out_x = fx;
	*out_y = fy;
	return true;
}

static bool parse_word_and_opt_double(dd_string text, dd_string* out_word, double* out_n)
{
	size_t i = 0;
	while (i < text.len && (text.p[i] == ' ' || text.p[i] == '\t'))
	{
		++i;
	}
	const size_t w_start = i;
	while (i < text.len && text.p[i] != ' ' && text.p[i] != '\t')
	{
		++i;
	}
	if (i == w_start)
	{
		return false;
	}
	*out_word = dd_string_make(text.p + w_start, i - w_start);
	*out_n = 1.0;
	while (i < text.len && (text.p[i] == ' ' || text.p[i] == '\t'))
	{
		++i;
	}
	const size_t n_start = i;
	while (i < text.len && text.p[i] != ' ' && text.p[i] != '\t')
	{
		++i;
	}
	if (i > n_start)
	{
		double parsed = 1.0;
		if (txt_number_parse_double(dd_string_make(text.p + n_start, i - n_start), &parsed))
		{
			*out_n = parsed;
		}
	}
	return true;
}

static dd_string form_name(iw3_display_form form)
{
	switch (form)
	{
	case IW3_DISPLAY_FORM_PHOTO: return iw3_cs("photo");
	case IW3_DISPLAY_FORM_MEDIA: return iw3_cs("player");
	case IW3_DISPLAY_FORM_FILE: return iw3_cs("file");
	case IW3_DISPLAY_FORM_FOLDER: return iw3_cs("folder");
	case IW3_DISPLAY_FORM_COMPARISON: return iw3_cs("comparison");
	case IW3_DISPLAY_FORM_SUMMARY: return iw3_cs("summary");
	case IW3_DISPLAY_FORM_NONE: break;
	}
	return iw3_cs("nothing");
}

static iw3_folder_item_view collection_visible_items(const iw3_collection_state* c)
{
	return (iw3_folder_item_view){(const iw3_folder_item*)c->visible_items.p, c->visible_items.count};
}

static iw3_display_form display_form(const iw3_view_state* vs, const iw3_display_state* display)
{
	(void)display;
	if (vs->selected.items.count == 0)
	{
		return IW3_DISPLAY_FORM_NONE;
	}
	iw3_item_kind kinds[3];
	const size_t n = vs->selected.items.count < 3 ? vs->selected.items.count : 3;
	for (size_t i = 0; i < n; ++i)
	{
		const iw3_item* it = iw3_item_set_at(&vs->selected, i);
		kinds[i] = it != NULL ? it->kind : IW3_ITEM_OTHER;
	}
	return iw3_display_choose((iw3_item_kind_view){kinds, n});
}

static dd_string display_item1_path(const iw3_view_state* vs, const iw3_display_state* display)
{
	const dd_string shown = iw3_view_items_path();
	if (shown.len != 0)
	{
		return shown;
	}
	if (display == NULL || !iw3_display_state_is_one(display))
	{
		return iw3_string_empty();
	}
	if (display->item1_key != 0)
	{
		const iw3_item* item = iw3_listing_find(&vs->listing, display->item1_key);
		if (item != NULL)
		{
			return item->path;
		}
	}
	if (display->selected_texture1 != NULL)
	{
		return display->selected_texture1->path;
	}
	return iw3_string_empty();
}

static dd_string appearance_name(iw3_appearance appearance)
{
	switch (appearance)
	{
	case IW3_APPEARANCE_LIGHT: return iw3_cs("light");
	case IW3_APPEARANCE_DARK: return iw3_cs("dark");
	case IW3_APPEARANCE_SYSTEM: break;
	}
	return iw3_cs("system");
}

static dd_string repeat_name(iw3_media_repeat repeat)
{
	switch (repeat)
	{
	case IW3_REPEAT_ALL: return iw3_cs("all");
	case IW3_REPEAT_ONE: return iw3_cs("one");
	case IW3_REPEAT_NONE: break;
	}
	return iw3_cs("none");
}

static dd_string path_filename(dd_string path)
{
	return sys_path_file_name(path);
}

static bool is_task_view(iw3_view_type v)
{
	return v == IW3_VIEW_TYPE_CONVERT || v == IW3_VIEW_TYPE_RENAME || v == IW3_VIEW_TYPE_EDIT ||
	       v == IW3_VIEW_TYPE_MEDIA_EDIT;
}

/* ---- What the window shows ----------------------------------------------------------------------------------- */

void iw3_mcp_write_view(ui_agent_out* out, size_t listed)
{
	const iw3_app_state* app = iw3_app_state_get();
	const iw3_view_state* vs = iw3_view_state_instance();
	const iw3_folder_item_view visible = collection_visible_items(&app->collection);
	const iw3_display_state* display = vs->display;
	const iw3_display_form form = display_form(vs, display);
	const dd_string view = iw3_mcp_view_name();
	txt_json_writer* json = out->json;

	txt_json_writer_member_text(json, iw3_cs("folder"), app->folder);
	txt_json_writer_member_text(json, iw3_cs("view"), view);
	txt_json_writer_member_text(json, iw3_cs("display"), form_name(form));
	txt_json_writer_member_boolean(json, iw3_cs("fullscreen"), app->fullscreen);
	txt_json_writer_member_boolean(json, iw3_cs("folder_tree"), app->show_tree);
	txt_json_writer_member_boolean(json, iw3_cs("mode_bar"), app->show_mode_bar);
	txt_json_writer_member_boolean(json, iw3_cs("photos_only"), app->collection.photos_only);
	txt_json_writer_member_boolean(json, iw3_cs("favorite"), iw3_frame_is_favorite_folder(app->folder));
	txt_json_writer_member_boolean(json, iw3_cs("verbose_metadata"), iw3_view_items_verbose_metadata());
	txt_json_writer_member_boolean(json, iw3_cs("split_compare"), iw3_view_items_split_compare());

	const dd_string pinned = iw3_view_items_pinned_path();
	if (pinned.len != 0)
	{
		txt_json_writer_member_text(json, iw3_cs("pinned"), path_filename(pinned));
	}

	txt_json_writer_member_text(json, iw3_cs("appearance"), appearance_name(iw3_theme_choice()));
	txt_json_writer_member_boolean(json, iw3_cs("scanning"), app->scanning);

	const iw3_view_ops* task_ops = iw3_frame_task_active() ? iw3_frame_view_ops(app->active_view) : NULL;
	const dd_string status_line = (task_ops != NULL && task_ops->status != NULL)
	                                  ? task_ops->status(iw3_view_state_instance())
	                                  : iw3_cs(app->status_text);
	txt_json_writer_member_text(json, iw3_cs("status"), status_line);

	txt_json_writer_member_integer(json, iw3_cs("items"), (int64_t)visible.len);
	txt_json_writer_key(json, iw3_cs("shown"));
	txt_json_writer_array(json);
	for (size_t i = 0; i < visible.len && i < listed; ++i)
	{
		txt_json_writer_text(json, path_filename(visible.p[i].path));
	}
	txt_json_writer_end_array(json);

	txt_json_writer_member_integer(json, iw3_cs("selected"), (int64_t)vs->selected.items.count);
	txt_json_writer_key(json, iw3_cs("selection"));
	txt_json_writer_array(json);
	for (size_t i = 0; i < vs->selected.items.count && i < listed; ++i)
	{
		const iw3_item* item = iw3_item_set_at(&vs->selected, i);
		if (item != NULL)
		{
			txt_json_writer_text(json, item->name);
		}
	}
	txt_json_writer_end_array(json);

	if (vs->focus_key != 0)
	{
		const iw3_item* focused = iw3_listing_find(&vs->listing, vs->focus_key);
		if (focused != NULL)
		{
			txt_json_writer_member_text(json, iw3_cs("focused"), focused->name);
		}
	}

	const dd_string shown_pic = display_item1_path(vs, display);
	txt_json_writer_member_text(json, iw3_cs("shown_picture"), shown_pic);
	txt_json_writer_member_boolean(json, iw3_cs("slideshow"), iw3_view_items_slideshow());

	if (iw3_view_items_can_zoom())
	{
		txt_json_writer_key(json, iw3_cs("zoom"));
		txt_json_writer_object(json);
		txt_json_writer_member_integer(json, iw3_cs("percent"), (int64_t)iw3_view_items_zoom_percent());
		txt_json_writer_member_boolean(json, iw3_cs("fit"), iw3_view_items_fit());
		txt_json_writer_member_boolean(json, iw3_cs("zoomed_in"), iw3_view_items_zoomed_in());
		txt_json_writer_end_object(json);
	}

	if (iw3_frame_other_screen_shown())
	{
		txt_json_writer_key(json, iw3_cs("other_screen"));
		txt_json_writer_object(json);
		txt_json_writer_member_integer(json, iw3_cs("zoom_percent"), (int64_t)iw3_view_presentation_zoom_percent(vs));
		txt_json_writer_member_boolean(json, iw3_cs("zoomed_in"), iw3_view_presentation_zoomed_in(vs));
		txt_json_writer_member_boolean(json, iw3_cs("frames_window"), iw3_view_presentation_frames_window(vs));
		txt_json_writer_member_boolean(json, iw3_cs("framed_in_window"),
		                               iw3_view_items_other_shown_frame().width > 0.0f);
		iw3_pointd close_pt = {0};
		if (iw3_view_presentation_close_at(&close_pt))
		{
			txt_json_writer_key(json, iw3_cs("close_at"));
			txt_json_writer_array(json);
			txt_json_writer_number(json, round(close_pt.x * 1000.0) / 1000.0);
			txt_json_writer_number(json, round(close_pt.y * 1000.0) / 1000.0);
			txt_json_writer_end_array(json);
		}
		txt_json_writer_end_object(json);
	}

	const iw3_playback_status* pstatus = iw3_view_items_playback_status();
	if (pstatus != NULL && form == IW3_DISPLAY_FORM_MEDIA)
	{
		txt_json_writer_key(json, iw3_cs("media"));
		txt_json_writer_object(json);
		const double pos_sec = (double)pstatus->position / (double)IW3_TICKS_PER_SECOND;
		const double len_sec = pstatus->has_duration ? (double)pstatus->duration / (double)IW3_TICKS_PER_SECOND : 0.0;
		txt_json_writer_member_number(json, iw3_cs("position"), round(pos_sec * 1000.0) / 1000.0);
		txt_json_writer_member_number(json, iw3_cs("length"), len_sec);
		txt_json_writer_member_boolean(json, iw3_cs("playing"), pstatus->state == IW3_PLAYBACK_PLAYING);
		txt_json_writer_member_boolean(json, iw3_cs("muted"), pstatus->muted);
		txt_json_writer_member_number(json, iw3_cs("volume"), (double)pstatus->volume);
		const dd_string sub = iw3_view_items_subtitle();
		if (sub.len != 0)
		{
			txt_json_writer_member_text(json, iw3_cs("subtitle"), sub);
		}
		txt_json_writer_end_object(json);
	}

	const iw3_playback_options* playback = iw3_view_items_playback();
	if (playback != NULL)
	{
		txt_json_writer_key(json, iw3_cs("playback"));
		txt_json_writer_object(json);
		txt_json_writer_member_integer(json, iw3_cs("volume"), (int64_t)playback->volume);
		txt_json_writer_member_boolean(json, iw3_cs("muted"), playback->muted);
		txt_json_writer_member_boolean(json, iw3_cs("auto_play"), playback->auto_play);
		txt_json_writer_member_boolean(json, iw3_cs("auto_advance"), playback->auto_advance);
		txt_json_writer_member_boolean(json, iw3_cs("resume"), playback->resume);
		txt_json_writer_member_text(json, iw3_cs("repeat"), repeat_name(playback->repeat));
		txt_json_writer_member_text(json, iw3_cs("audio_output"),
		                            playback->audio_output[0] != '\0' ? iw3_cs(playback->audio_output)
		                                                              : iw3_cs("default"));
		txt_json_writer_end_object(json);
	}

	if (task_ops != NULL)
	{
		const dd_string title = task_ops->title != NULL ? task_ops->title(iw3_view_state_instance())
		                                                : iw3_string_empty();
		const iw3_view_progress p = task_ops->progress != NULL ? task_ops->progress(iw3_view_state_instance())
		                                                       : (iw3_view_progress){0};
		const bool busy = p.shown || (task_ops->reviewing != NULL && task_ops->reviewing(iw3_view_state_instance()));
		txt_json_writer_key(json, iw3_cs("task"));
		txt_json_writer_object(json);
		txt_json_writer_member_text(json, iw3_cs("title"), title);
		txt_json_writer_member_text(json, iw3_cs("status"), status_line);
		txt_json_writer_member_boolean(json, iw3_cs("busy"), busy);
		txt_json_writer_end_object(json);
	}

	if (out->text != NULL)
	{
		uint8_t tbuf[8192];
		ld_string_buf_add(out->text, iw3_mcp_view_text(dd_slice_of(tbuf, sizeof tbuf), listed));
	}
}

dd_string iw3_mcp_view_text(dd_slice_u8 storage, size_t listed)
{
	ld_string_buf sb = ld_string_buf_make(storage);
	const iw3_app_state* app = iw3_app_state_get();
	const iw3_view_state* vs = iw3_view_state_instance();
	const iw3_folder_item_view visible = collection_visible_items(&app->collection);
	const iw3_display_state* display = vs->display;
	const iw3_display_form form = display_form(vs, display);

	ld_string_buf_add(&sb, app->folder);
	ld_string_buf_add(&sb, iw3_cs(" - "));
	ld_string_buf_add(&sb, iw3_mcp_view_name());
	ld_string_buf_add(&sb, iw3_cs(" view: "));
	iw3_mcp_buf_add_u64(&sb, (uint64_t)visible.len);
	ld_string_buf_add(&sb, iw3_cs(" items, "));
	iw3_mcp_buf_add_u64(&sb, (uint64_t)vs->selected.items.count);
	ld_string_buf_add(&sb, iw3_cs(" selected"));
	if (form != IW3_DISPLAY_FORM_NONE)
	{
		ld_string_buf_add(&sb, iw3_cs(", shown as "));
		ld_string_buf_add(&sb, form_name(form));
	}
	if (iw3_frame_task_active())
	{
		const iw3_view_ops* task_ops = iw3_frame_view_ops(app->active_view);
		if (task_ops != NULL)
		{
			const dd_string title = task_ops->title != NULL ? task_ops->title(iw3_view_state_instance())
			                                                : iw3_string_empty();
			const dd_string status_line = task_ops->status != NULL ? task_ops->status(iw3_view_state_instance())
			                                                       : iw3_string_empty();
			ld_string_buf_add(&sb, iw3_cs(". The task "));
			ld_string_buf_add(&sb, title);
			ld_string_buf_add(&sb, iw3_cs(": "));
			ld_string_buf_add(&sb, status_line);
		}
	}
	for (size_t i = 0; i < visible.len && i < listed; ++i)
	{
		ld_string_buf_add(&sb, iw3_cs("\n  "));
		ld_string_buf_add(&sb, path_filename(visible.p[i].path));
	}
	return ld_string_buf_text(&sb);
}

/* ---- navigate & select --------------------------------------------------------------------------------------- */

static bool navigate_ready(void* ctx)
{
	(void)ctx;
	const iw3_app_state* app = iw3_app_state_get();
	return !app->scanning && !iw3_view_items_loading();
}

static void navigate_answer(void* ctx, bool ready, ui_agent_result* result)
{
	(void)ctx;
	txt_json_writer* json = ui_agent_result_json(result);
	txt_json_writer_object(json);
	ui_agent_out out = {.json = json, .text = &result->text};
	iw3_mcp_write_view(&out, 20);
	txt_json_writer_member_boolean(json, iw3_cs("settled"), ready);
	txt_json_writer_end_object(json);
	if (!ready)
	{
		ld_string_buf_add(&result->text, iw3_cs("\nStill busy: wait_until_idle waits for it."));
	}
}

static void tool_navigate(void* ctx, ui_agent_call* call)
{
	(void)ctx;
	const dd_string path = ui_agent_arg_text(call, iw3_cs("path"), iw3_string_empty());
	sys_file_info info;
	dd_error err = {0};
	if (path.len == 0 || sys_path_info(path, &info, &err) != DD_OK)
	{
		char msg[IW3_PATH_CAP + 64];
		const int n = snprintf(msg, sizeof msg, "There is no folder or file at %.*s", (int)path.len,
		                       path.p != NULL ? (const char*)path.p : "");
		ui_agent_result_fail(ui_agent_call_result(call),
		                     n > 0 ? dd_string_make((const uint8_t*)msg, (size_t)n) : iw3_cs("Path not found"));
		return;
	}
	if (iw3_mcp_refused_while_modal(call))
	{
		return;
	}

	const bool is_dir = info.kind == SYS_KIND_DIRECTORY;
	bool opened = false;
	if (is_dir)
	{
		opened = iw3_frame_open_folder(path, true, true, iw3_string_empty());
	}
	else
	{
		const dd_string parent = sys_path_folder(path);
		opened = iw3_frame_open_folder(parent, true, true, path);
	}
	if (!opened)
	{
		char msg[IW3_PATH_CAP + 64];
		const int n = snprintf(msg, sizeof msg, "ImageWalker could not open %.*s", (int)path.len,
		                       path.p != NULL ? (const char*)path.p : "");
		ui_agent_result_fail(ui_agent_call_result(call),
		                     n > 0 ? dd_string_make((const uint8_t*)msg, (size_t)n) : iw3_cs("Could not open path"));
		return;
	}

	const uint32_t timeout_ms = (uint32_t)(iw3_mcp_wait_seconds(call) * 1000.0);
	ui_agent_call_answer_when(call, navigate_ready, NULL, IW3_SETTLED_QUIET_MS, timeout_ms, true, navigate_answer,
	                          NULL);
}

static bool select_ready(void* ctx)
{
	(void)ctx;
	const iw3_app_state* app = iw3_app_state_get();
	return !app->scanning && !iw3_view_items_loading() && iw3_mcp_window_caught_up();
}

static void select_answer(void* ctx, bool ready, ui_agent_result* result)
{
	(void)ctx;
	txt_json_writer* json = ui_agent_result_json(result);
	txt_json_writer_object(json);
	ui_agent_out out = {.json = json, .text = &result->text};
	iw3_mcp_write_view(&out, 20);
	txt_json_writer_member_boolean(json, iw3_cs("settled"), ready);
	txt_json_writer_end_object(json);
	if (!ready)
	{
		ld_string_buf_add(&result->text, iw3_cs("\nStill busy: wait_until_idle waits for it."));
	}
}

static void tool_select(void* ctx, ui_agent_call* call)
{
	(void)ctx;
	if (!iw3_frame_is_open())
	{
		ui_agent_result_fail(ui_agent_call_result(call), iw3_cs("ImageWalker's window is not open"));
		return;
	}
	const iw3_app_state* app = iw3_app_state_get();
	const iw3_folder_item_view visible = collection_visible_items(&app->collection);
	dd_string names[256];
	const size_t ncount = ui_agent_arg_texts(call, iw3_cs("names"), (dd_slice_string){names, 256});

	dd_string found_paths[256];
	size_t found_count = 0;
	char missing_buf[2048];
	ld_string_buf missing_sb = ld_string_buf_make(dd_slice_of((uint8_t*)missing_buf, sizeof missing_buf));
	size_t missing_count = 0;

	for (size_t i = 0; i < ncount && i < 256; ++i)
	{
		const dd_string wanted = names[i];
		bool matched = false;
		for (size_t vi = 0; vi < visible.len; ++vi)
		{
			if (iw3_text_ieq(path_filename(visible.p[vi].path), wanted))
			{
				found_paths[found_count++] = visible.p[vi].path;
				matched = true;
				break;
			}
		}
		if (!matched)
		{
			if (missing_count > 0)
			{
				ld_string_buf_add(&missing_sb, iw3_cs(", "));
			}
			ld_string_buf_add(&missing_sb, wanted);
			++missing_count;
		}
	}

	if (found_count == 0 || missing_count > 0)
	{
		char msg[2300];
		const dd_string missing_str = missing_count > 0 ? ld_string_buf_text(&missing_sb) : iw3_cs("none named");
		const int n = snprintf(msg, sizeof msg, "Not among the items shown: %.*s. ui_state names them.",
		                       (int)missing_str.len, (const char*)missing_str.p);
		ui_agent_result_fail(ui_agent_call_result(call), n > 0 ? dd_string_make((const uint8_t*)msg, (size_t)n)
		                                                       : iw3_cs("Not among the items shown"));
		return;
	}

	if (iw3_mcp_refused_while_modal(call))
	{
		return;
	}

	iw3_view_state* vs = iw3_view_state_instance();
	for (size_t i = 0; i < found_count; ++i)
	{
		for (size_t oi = 0; oi < vs->listing.order.count; ++oi)
		{
			const iw3_item* it = iw3_listing_at_order(&vs->listing, oi);
			if (it != NULL && iw3_path_equal(it->path, found_paths[i]))
			{
				if (i == 0 || (it->ui_state & UI_ITEM_SELECTED) == 0)
				{
					iw3_view_items_select_index((int32_t)oi, false, i > 0);
				}
				break;
			}
		}
	}
	if (ui_agent_arg_flag(call, iw3_cs("open"), false))
	{
		iw3_frame_activate_item(found_paths[0]);
	}
	else
	{
		iw3_commands_update_state();
	}

	const uint32_t timeout_ms = (uint32_t)(iw3_mcp_wait_seconds(call) * 1000.0);
	ui_agent_call_answer_when(call, select_ready, NULL, IW3_SETTLED_QUIET_MS, timeout_ms, true, select_answer, NULL);
}

/* ---- Task views: task_state & task_set ----------------------------------------------------------------------- */

static void write_task_snapshot(ui_agent_result* result, size_t offset, size_t limit)
{
	iw3_view_state* vs = iw3_view_state_instance();
	const iw3_app_state* app = iw3_app_state_get();
	const iw3_view_type mode = app->active_view;
	const iw3_view_ops* ops = iw3_frame_view_ops(mode);

	if (!iw3_frame_is_open() || !is_task_view(mode) || ops == NULL)
	{
		ui_agent_result_fail(result, iw3_cs("No task is open: command_run convert, batch_rename or edit opens one."));
		return;
	}

	iw3_commands_update_state();
	txt_json_writer* json = ui_agent_result_json(result);
	const dd_string title = ops->operation_name != NULL ? ops->operation_name(vs)
	                                                    : (ops->title != NULL ? ops->title(vs) : iw3_string_empty());
	const dd_string status = ops->status != NULL ? ops->status(vs) : iw3_string_empty();
	const iw3_view_progress progress = ops->progress != NULL ? ops->progress(vs) : (iw3_view_progress){0, 0, false};
	const bool busy = progress.shown || (ops->reviewing != NULL && ops->reviewing(vs));

	txt_json_writer_object(json);
	txt_json_writer_member_text(json, iw3_cs("title"), title);
	txt_json_writer_member_text(json, iw3_cs("status"), status);
	txt_json_writer_member_boolean(json, iw3_cs("busy"), busy);

	ld_string_buf_add(&result->text, title);
	ld_string_buf_add(&result->text, iw3_cs(": "));
	ld_string_buf_add(&result->text, status);

	const iw3_view_bars* bars = ops->bars != NULL ? ops->bars(vs) : NULL;
	txt_json_writer_key(json, iw3_cs("commands"));
	txt_json_writer_array(json);
	if (bars != NULL)
	{
		const iw3_bar_entry* lists[2] = {bars->bottom_leading, bars->bottom};
		const uint32_t counts[2] = {bars->bottom_leading_count, bars->bottom_count};
		for (size_t li = 0; li < 2; ++li)
		{
			for (uint32_t ei = 0; ei < counts[li]; ++ei)
			{
				const iw3_command id = (iw3_command)lists[li][ei].command;
				if (id == IW3_CMD_NONE)
				{
					continue;
				}
				const dd_string cname = iw3_command_name(id);
				const dd_string ctext = iw3_command_text(id);
				const bool enabled = iw3_command_enabled(id);
				const bool visible = iw3_command_visible(id);
				const dd_string why_disabled = iw3_command_disabled_reason(id);

				uint8_t mbuf[IW3_LINE_CAP];
				const ui_mnemonic mn = ui_mnemonic_parse(ctext, dd_slice_of(mbuf, sizeof mbuf));

				txt_json_writer_object(json);
				txt_json_writer_member_text(json, iw3_cs("name"), cname);
				txt_json_writer_member_text(json, iw3_cs("text"), mn.text);
				txt_json_writer_member_boolean(json, iw3_cs("enabled"), enabled);
				txt_json_writer_member_boolean(json, iw3_cs("visible"), visible);
				if (!enabled && why_disabled.len != 0)
				{
					txt_json_writer_member_text(json, iw3_cs("why_disabled"), why_disabled);
				}
				txt_json_writer_end_object(json);
			}
		}
	}
	txt_json_writer_end_array(json);

	/* Panel controls and review table via semantic snapshot. */
	ui_window* window = iw3_frame_window();
	const ui_snapshot* snapshot = NULL;
	dd_pack pack = dd_pack_alloc(iw3_alloc());
	size_t total_rows = 0;
	size_t collisions = 0;
	size_t replacements = 0;
	size_t skips = 0;
	size_t blocked_rows = 0;

	if (window != NULL && ui_window_snapshot(window, &pack, &snapshot) == DD_OK && snapshot != NULL)
	{
		const ui_snapshot_node_list nodes = ui_snapshot_nodes(snapshot);
		const uint32_t client_view_idx = ops->view()->index;

		txt_json_writer_key(json, iw3_cs("panel"));
		txt_json_writer_array(json);
		for (size_t i = 0; i < nodes.len; ++i)
		{
			const ui_snapshot_node* n = &nodes.p[i];
			if (n->view != client_view_idx)
			{
				continue;
			}
			const char* kind_str = NULL;
			if (n->role == UI_ROLE_CHECK_BOX)
			{
				kind_str = "check";
			}
			else if (n->role == UI_ROLE_RADIO || n->role == UI_ROLE_SWITCH)
			{
				kind_str = "radio";
			}
			else if (n->role == UI_ROLE_SLIDER)
			{
				kind_str = "slider";
			}
			else if (n->role == UI_ROLE_COMBO_BOX)
			{
				kind_str = "choice";
			}
			else if (n->role == UI_ROLE_EDIT || n->role == UI_ROLE_SPIN_BOX)
			{
				kind_str = "edit";
			}
			else if (n->role == UI_ROLE_BUTTON || n->role == UI_ROLE_LINK)
			{
				kind_str = "button";
			}
			else
			{
				continue;
			}

			const dd_string label = ui_snapshot_string(snapshot, n->name);
			const dd_string val_text = ui_snapshot_string(snapshot, n->text);
			if (label.len == 0 && val_text.len == 0)
			{
				continue;
			}
			const bool enabled = (n->state & UI_STATE_DISABLED) == 0;
			const bool checked = (n->state & UI_STATE_CHECKED) != 0;

			txt_json_writer_object(json);
			txt_json_writer_member_text(json, iw3_cs("label"), label);
			txt_json_writer_member_text(json, iw3_cs("kind"), iw3_cs(kind_str));
			txt_json_writer_member_boolean(json, iw3_cs("enabled"), enabled);
			if (n->role == UI_ROLE_CHECK_BOX || n->role == UI_ROLE_RADIO || n->role == UI_ROLE_SWITCH)
			{
				txt_json_writer_member_boolean(json, iw3_cs("checked"), checked);
			}
			if (n->role == UI_ROLE_SLIDER)
			{
				txt_json_writer_member_integer(json, iw3_cs("value"), (int64_t)n->value);
				txt_json_writer_member_integer(json, iw3_cs("minimum"), (int64_t)n->min);
				txt_json_writer_member_integer(json, iw3_cs("maximum"), (int64_t)n->max);
			}
			if (val_text.len != 0)
			{
				txt_json_writer_member_text(json, iw3_cs("text"), val_text);
			}
			txt_json_writer_end_object(json);

			if (label.len != 0)
			{
				ld_string_buf_add(&result->text, iw3_cs("\n  "));
				ld_string_buf_add(&result->text, iw3_cs(kind_str));
				ld_string_buf_add(&result->text, iw3_cs(" "));
				ld_string_buf_add(&result->text, label);
				if (n->role == UI_ROLE_SLIDER)
				{
					ld_string_buf_add(&result->text, iw3_cs(" = "));
					iw3_mcp_buf_add_i64(&result->text, (int64_t)n->value);
				}
				else if (n->role == UI_ROLE_CHECK_BOX || n->role == UI_ROLE_RADIO || n->role == UI_ROLE_SWITCH)
				{
					ld_string_buf_add(&result->text, iw3_cs(checked ? " [x]" : " [ ]"));
				}
				else if (val_text.len != 0)
				{
					ld_string_buf_add(&result->text, iw3_cs(" = '"));
					ld_string_buf_add(&result->text, val_text);
					ld_string_buf_add(&result->text, iw3_cs("'"));
				}
				if (!enabled)
				{
					ld_string_buf_add(&result->text, iw3_cs(" (disabled)"));
				}
			}
		}
		txt_json_writer_end_array(json);

		const iw3_task_ops* const tops = iw3_task_ops_for_view(app->active_view);
		bool can_run = false;
		char block_buf[IW3_LINE_CAP];
		dd_string block_reason = iw3_string_empty();
		if (tops != NULL && tops->plan_rows != NULL)
		{
			dd_arena scratch;
			dd_arena_init_growable(&scratch, iw3_alloc(), 0);
			iw3_task_plan_counts counts = {0};
			const size_t cap = limit > 0 ? limit : 1;
			iw3_task_plan_row_info* const rows = (iw3_task_plan_row_info*)
				dd_arena_alloc(&scratch, cap * sizeof *rows, _Alignof(iw3_task_plan_row_info));
			const size_t got = rows != NULL && limit > 0
			                       ? tops->plan_rows(offset, (iw3_task_plan_row_info_slice){rows, limit}, &counts,
			                                         &scratch)
			                       : 0;
			if (limit == 0)
			{
				(void)tops->plan_rows(0, (iw3_task_plan_row_info_slice){NULL, 0}, &counts, &scratch);
			}
			total_rows = counts.total;
			collisions = counts.collisions;
			skips = counts.skips;

			txt_json_writer_key(json, iw3_cs("plan_rows"));
			txt_json_writer_array(json);
			for (size_t r = 0; r < got; ++r)
			{
				const iw3_task_plan_row_info* const row = &rows[r];
				if (row->replace)
				{
					++replacements;
				}
				if (dd_string_eq(row->state, iw3_cs("blocked")))
				{
					++blocked_rows;
				}
				txt_json_writer_object(json);
				txt_json_writer_member_text(json, iw3_cs("source"), row->source);
				txt_json_writer_member_text(json, iw3_cs("destination"), row->destination);
				txt_json_writer_member_text(json, iw3_cs("state"), row->state);
				txt_json_writer_member_text(json, iw3_cs("change"), row->change);
				txt_json_writer_member_boolean(json, iw3_cs("replace"), row->replace);
				if (row->detail.len != 0)
				{
					txt_json_writer_member_text(json, iw3_cs("detail"), row->detail);
				}
				txt_json_writer_end_object(json);
			}
			txt_json_writer_end_array(json);
			txt_json_writer_member_boolean(json, iw3_cs("more_rows"), offset + got < total_rows);
			dd_arena_free(&scratch);

			can_run = tops->can_run != NULL ? tops->can_run() : (blocked_rows == 0 && total_rows > 0);
			if (!can_run && tops->block_reason != NULL)
			{
				block_reason = tops->block_reason(dd_slice_of(block_buf, sizeof block_buf));
			}
		}
		else
		{
			txt_json_writer_key(json, iw3_cs("plan_rows"));
			txt_json_writer_array(json);
			txt_json_writer_end_array(json);
			txt_json_writer_member_boolean(json, iw3_cs("more_rows"), false);
			can_run = false;
		}
		txt_json_writer_member_integer(json, iw3_cs("rows"), (int64_t)total_rows);
		txt_json_writer_member_boolean(json, iw3_cs("can_run"), can_run);
		if (block_reason.len != 0)
		{
			txt_json_writer_member_text(json, iw3_cs("block_reason"), block_reason);
		}
		txt_json_writer_member_integer(json, iw3_cs("collisions"), (int64_t)collisions);
		txt_json_writer_member_integer(json, iw3_cs("replacements"), (int64_t)replacements);
		txt_json_writer_member_integer(json, iw3_cs("skips"), (int64_t)skips);
		txt_json_writer_end_object(json);

		if (pack.allocated && snapshot != NULL)
		{
			dd_block_free(&snapshot->block, iw3_alloc());
		}
		return;
	}
	else
	{
		txt_json_writer_key(json, iw3_cs("panel"));
		txt_json_writer_array(json);
		txt_json_writer_end_array(json);
		txt_json_writer_key(json, iw3_cs("plan_rows"));
		txt_json_writer_array(json);
		txt_json_writer_end_array(json);
		txt_json_writer_member_boolean(json, iw3_cs("more_rows"), false);
	}

	txt_json_writer_member_integer(json, iw3_cs("rows"), (int64_t)total_rows);
	txt_json_writer_member_boolean(json, iw3_cs("can_run"), blocked_rows == 0 && total_rows > 0);
	txt_json_writer_member_integer(json, iw3_cs("collisions"), (int64_t)collisions);
	txt_json_writer_member_integer(json, iw3_cs("replacements"), (int64_t)replacements);
	txt_json_writer_member_integer(json, iw3_cs("skips"), (int64_t)skips);
	txt_json_writer_end_object(json);

	if (pack.allocated && snapshot != NULL)
	{
		dd_block_free(&snapshot->block, iw3_alloc());
	}
}

static void tool_task_state(void* ctx, ui_agent_call* call)
{
	(void)ctx;
	double off_val = 0.0;
	double lim_val = 100.0;
	(void)ui_agent_arg_number(call, iw3_cs("offset"), &off_val);
	(void)ui_agent_arg_number(call, iw3_cs("limit"), &lim_val);
	const size_t offset = off_val > 0.0 ? (size_t)off_val : 0;
	const int32_t lim_i = (int32_t)lim_val;
	const size_t limit = (size_t)(lim_i < 0 ? 0 : (lim_i > 500 ? 500 : lim_i));
	write_task_snapshot(ui_agent_call_result(call), offset, limit);
}

static bool task_set_ready(void* ctx)
{
	(void)ctx;
	return iw3_mcp_window_caught_up();
}

static void task_set_answer(void* ctx, bool ready, ui_agent_result* result)
{
	(void)ctx;
	(void)ready;
	write_task_snapshot(result, 0, 100);
}

static void tool_task_set(void* ctx, ui_agent_call* call)
{
	(void)ctx;
	const iw3_app_state* app = iw3_app_state_get();
	if (!iw3_frame_is_open() || !is_task_view(app->active_view))
	{
		ui_agent_result_fail(ui_agent_call_result(call),
		                     iw3_cs("No task is open: command_run convert, batch_rename or edit opens one."));
		return;
	}
	if (iw3_mcp_refused_while_modal(call))
	{
		return;
	}

	const dd_string label = ui_agent_arg_text(call, iw3_cs("label"), iw3_string_empty());
	const dd_string value = ui_agent_arg_text(call, iw3_cs("value"), iw3_string_empty());

	ui_window* window = iw3_frame_window();
	const iw3_view_ops* ops = iw3_frame_view_ops(app->active_view);
	dd_pack pack = dd_pack_alloc(iw3_alloc());
	const ui_snapshot* snapshot = NULL;
	if (window == NULL || ops == NULL || ui_window_snapshot(window, &pack, &snapshot) != DD_OK || snapshot == NULL)
	{
		ui_agent_result_fail(ui_agent_call_result(call), iw3_cs("Could not read task panel"));
		return;
	}

	const ui_snapshot_node_list nodes = ui_snapshot_nodes(snapshot);
	const uint32_t client_view_idx = ops->view()->index;
	bool applied = false;

	for (size_t i = 0; i < nodes.len; ++i)
	{
		const ui_snapshot_node* n = &nodes.p[i];
		if (n->view != client_view_idx)
		{
			continue;
		}
		const dd_string nlabel = ui_snapshot_string(snapshot, n->name);
		if (txt_icmp(nlabel, label) != 0)
		{
			continue;
		}
		if ((n->state & UI_STATE_DISABLED) != 0)
		{
			break;
		}

		ui_action act;
		memset(&act, 0, sizeof act);
		act.via = UI_VIA_AGENT;
		act.view = n->view;
		act.id = n->id;
		act.key = n->key;

		if (n->role == UI_ROLE_CHECK_BOX)
		{
			const bool want = txt_icmp(value, iw3_cs("true")) == 0 || txt_icmp(value, iw3_cs("1")) == 0 ||
			                  txt_icmp(value, iw3_cs("on")) == 0;
			const bool is_off = txt_icmp(value, iw3_cs("false")) == 0 || txt_icmp(value, iw3_cs("0")) == 0 ||
			                    txt_icmp(value, iw3_cs("off")) == 0;
			if (!want && !is_off)
			{
				break;
			}
			const bool checked = (n->state & UI_STATE_CHECKED) != 0;
			if (checked == want)
			{
				applied = true;
			}
			else
			{
				act.kind = UI_DO_PRESS;
				applied = ui_window_act(window, &act) == DD_OK;
			}
			break;
		}
		if (n->role == UI_ROLE_RADIO || n->role == UI_ROLE_SWITCH || n->role == UI_ROLE_BUTTON ||
		    n->role == UI_ROLE_LINK)
		{
			act.kind = UI_DO_PRESS;
			applied = ui_window_act(window, &act) == DD_OK;
			break;
		}
		if (n->role == UI_ROLE_SLIDER)
		{
			double num = 0.0;
			if (txt_number_parse_double(value, &num))
			{
				act.kind = UI_DO_SET_VALUE;
				act.number = num;
				applied = ui_window_act(window, &act) == DD_OK;
			}
			break;
		}
		if (n->role == UI_ROLE_EDIT || n->role == UI_ROLE_SPIN_BOX || n->role == UI_ROLE_COMBO_BOX)
		{
			act.kind = UI_DO_SET_TEXT;
			act.text = value;
			applied = ui_window_act(window, &act) == DD_OK;
			break;
		}
	}

	if (pack.allocated && snapshot != NULL)
	{
		dd_block_free(&snapshot->block, iw3_alloc());
	}

	if (!applied)
	{
		const iw3_task_ops* const tops = iw3_task_ops_for_view(app->active_view);
		if (tops != NULL && tops->set_control != NULL)
		{
			applied = tops->set_control(label, value);
		}
	}

	if (!applied)
	{
		char msg[512];
		const int n = snprintf(msg, sizeof msg, "The task's %.*s is not there, is dimmed, or does not take %.*s",
		                       (int)label.len, label.p != NULL ? (const char*)label.p : "", (int)value.len,
		                       value.p != NULL ? (const char*)value.p : "");
		ui_agent_result_fail(ui_agent_call_result(call),
		                     n > 0 ? dd_string_make((const uint8_t*)msg, (size_t)n) : iw3_cs("Task control not set"));
		return;
	}

	const uint32_t timeout_ms = (uint32_t)(iw3_mcp_wait_seconds(call) * 1000.0);
	ui_agent_call_answer_when(call, task_set_ready, NULL, IW3_SETTLED_QUIET_MS, timeout_ms, true, task_set_answer,
	                          NULL);
}

/* ---- Snapshot overlays (window, dialogs, menu) & full ui_state ----------------------------------------------- */

static uint32_t tiers_mask_from_options(const ui_agent_options* opts)
{
	uint32_t mask = 1u << UI_AGENT_TIER_READ;
	if (opts != NULL)
	{
		if (opts->allow.write)
		{
			mask |= 1u << UI_AGENT_TIER_WRITE;
		}
		if (opts->allow.capture)
		{
			mask |= 1u << UI_AGENT_TIER_CAPTURE;
		}
		if (opts->allow.network)
		{
			mask |= 1u << UI_AGENT_TIER_NETWORK;
		}
		if (opts->allow.dev)
		{
			mask |= 1u << UI_AGENT_TIER_DEV;
		}
		if (opts->allow.launch)
		{
			mask |= 1u << UI_AGENT_TIER_LAUNCH;
		}
	}
	return mask;
}

static bool node_in_subtree(const ui_snapshot_node_list nodes, size_t root, size_t idx)
{
	size_t cur = idx;
	while (cur != UINT32_MAX && cur < nodes.len)
	{
		if (cur == root)
		{
			return true;
		}
		cur = nodes.p[cur].parent;
	}
	return false;
}

static void write_snapshot_overlays(txt_json_writer* json, ui_window* window)
{
	const iw3_app_state* app = iw3_app_state_get();
	txt_json_writer_key(json, iw3_cs("window"));
	txt_json_writer_object(json);
	txt_json_writer_member_boolean(json, iw3_cs("folder_tree"), app->show_tree);
	txt_json_writer_member_boolean(json, iw3_cs("mode_bar"), app->show_mode_bar);
	txt_json_writer_member_boolean(json, iw3_cs("fullscreen"), app->fullscreen);
	txt_json_writer_end_object(json);

	if (window == NULL)
	{
		return;
	}
	dd_pack pack = dd_pack_alloc(iw3_alloc());
	const ui_snapshot* snap = NULL;
	if (ui_window_snapshot(window, &pack, &snap) != DD_OK || snap == NULL)
	{
		return;
	}

	const ui_snapshot_node_list nodes = ui_snapshot_nodes(snap);

	/* Dialogs: modal nodes (typically a dialog surface or modal view) */
	bool any_dialog = false;
	for (size_t i = 0; i < nodes.len; ++i)
	{
		const ui_snapshot_node* n = &nodes.p[i];
		if ((n->state & UI_STATE_MODAL) != 0 &&
		    (n->parent == UINT32_MAX || (nodes.p[n->parent].state & UI_STATE_MODAL) == 0))
		{
			if (!any_dialog)
			{
				txt_json_writer_key(json, iw3_cs("dialogs"));
				txt_json_writer_array(json);
				any_dialog = true;
			}
			txt_json_writer_object(json);
			dd_string title = ui_snapshot_string(snap, n->name);
			if (title.len == 0)
			{
				for (size_t j = i + 1; j < nodes.len; ++j)
				{
					if (!node_in_subtree(nodes, i, j))
					{
						continue;
					}
					if (nodes.p[j].role == UI_ROLE_HEADING || nodes.p[j].role == UI_ROLE_CAPTION ||
					    nodes.p[j].role == UI_ROLE_TEXT)
					{
						const dd_string cand = ui_snapshot_string(snap, nodes.p[j].name);
						if (cand.len != 0)
						{
							title = cand;
							break;
						}
					}
				}
			}
			txt_json_writer_member_text(json, iw3_cs("title"), title);

			txt_json_writer_key(json, iw3_cs("buttons"));
			txt_json_writer_array(json);
			for (size_t j = i + 1; j < nodes.len; ++j)
			{
				if (!node_in_subtree(nodes, i, j))
				{
					continue;
				}
				const ui_snapshot_node* c = &nodes.p[j];
				if (c->role == UI_ROLE_BUTTON || c->role == UI_ROLE_TOGGLE_BUTTON)
				{
					const dd_string bname = ui_snapshot_string(snap, c->name);
					if (bname.len != 0)
					{
						txt_json_writer_object(json);
						txt_json_writer_member_text(json, iw3_cs("text"), bname);
						txt_json_writer_member_boolean(json, iw3_cs("disabled"), (c->state & UI_STATE_DISABLED) != 0);
						txt_json_writer_end_object(json);
					}
				}
			}
			txt_json_writer_end_array(json);

			txt_json_writer_key(json, iw3_cs("fields"));
			txt_json_writer_array(json);
			for (size_t j = i + 1; j < nodes.len; ++j)
			{
				if (!node_in_subtree(nodes, i, j))
				{
					continue;
				}
				const ui_snapshot_node* c = &nodes.p[j];
				if (c->role == UI_ROLE_EDIT || c->role == UI_ROLE_SPIN_BOX || c->role == UI_ROLE_COMBO_BOX)
				{
					txt_json_writer_object(json);
					txt_json_writer_member_text(json, iw3_cs("label"), ui_snapshot_string(snap, c->name));
					txt_json_writer_member_text(json, iw3_cs("text"), ui_snapshot_string(snap, c->text));
					txt_json_writer_end_object(json);
				}
			}
			txt_json_writer_end_array(json);

			txt_json_writer_key(json, iw3_cs("rows"));
			txt_json_writer_array(json);
			for (size_t j = i + 1; j < nodes.len; ++j)
			{
				if (!node_in_subtree(nodes, i, j))
				{
					continue;
				}
				const ui_snapshot_node* c = &nodes.p[j];
				if (c->role == UI_ROLE_LIST_ITEM || c->role == UI_ROLE_ROW || c->role == UI_ROLE_TREE_ITEM)
				{
					const dd_string rname = ui_snapshot_string(snap, c->name);
					dd_string row_text = rname;
					if (txt_icmp(title, iw3_cs("Copy to")) == 0 || txt_icmp(title, iw3_cs("Move to")) == 0)
					{
						const dd_string fpath = iw3_folder_search_row_path(c->key);
						if (fpath.len != 0)
						{
							row_text = fpath;
						}
					}
					if (row_text.len != 0)
					{
						txt_json_writer_object(json);
						txt_json_writer_member_text(json, iw3_cs("text"), row_text);
						txt_json_writer_member_boolean(json, iw3_cs("selected"), (c->state & UI_STATE_SELECTED) != 0);
						txt_json_writer_end_object(json);
					}
				}
			}
			txt_json_writer_end_array(json);
			txt_json_writer_end_object(json);
		}
	}
	if (any_dialog)
	{
		txt_json_writer_end_array(json);
	}

	/* Menu: open popup menu surfaces */
	bool any_menu = false;
	for (size_t i = 0; i < nodes.len; ++i)
	{
		const ui_snapshot_node* n = &nodes.p[i];
		if (n->surface != 0 && n->role == UI_ROLE_MENU)
		{
			if (!any_menu)
			{
				txt_json_writer_key(json, iw3_cs("menu"));
				txt_json_writer_object(json);
				txt_json_writer_key(json, iw3_cs("levels"));
				txt_json_writer_array(json);
				any_menu = true;
			}
			txt_json_writer_object(json);
			txt_json_writer_key(json, iw3_cs("rows"));
			txt_json_writer_array(json);
			for (size_t j = i + 1; j < nodes.len && node_in_subtree(nodes, i, j); ++j)
			{
				const ui_snapshot_node* c = &nodes.p[j];
				if (c->role == UI_ROLE_MENU_ITEM || c->role == UI_ROLE_BUTTON)
				{
					const dd_string rtext = ui_snapshot_string(snap, c->name);
					if (rtext.len != 0)
					{
						txt_json_writer_object(json);
						txt_json_writer_member_text(json, iw3_cs("text"), rtext);
						txt_json_writer_member_boolean(json, iw3_cs("disabled"), (c->state & UI_STATE_DISABLED) != 0);
						txt_json_writer_member_boolean(json, iw3_cs("checked"), (c->state & UI_STATE_CHECKED) != 0);
						txt_json_writer_end_object(json);
					}
				}
			}
			txt_json_writer_end_array(json);
			txt_json_writer_end_object(json);
		}
	}
	if (any_menu)
	{
		txt_json_writer_end_array(json);
		txt_json_writer_end_object(json);
	}

	if (pack.allocated)
	{
		dd_block_free(&snap->block, iw3_alloc());
	}
}

static void write_full_ui_state(ui_agent_result* result, bool settled)
{
	txt_json_writer* json = ui_agent_result_json(result);
	txt_json_writer_object(json);
	ui_agent_out out = {.json = json, .text = &result->text};
	if (iw3_frame_is_open())
	{
		iw3_mcp_write_view(&out, 200);
	}
	write_snapshot_overlays(json, iw3_frame_window());
	txt_json_writer_member_boolean(json, iw3_cs("settled"), settled);
	txt_json_writer_end_object(json);
}

/* ---- status & wait_until_idle -------------------------------------------------------------------------------- */

typedef struct iw3_withheld_entry
{
	const char* tool;
	ui_agent_tier tier;
} iw3_withheld_entry;

static const iw3_withheld_entry iw3_withheld_list[] = {
	{"screenshot", UI_AGENT_TIER_CAPTURE},  {"ui_act", UI_AGENT_TIER_WRITE},         {"ui_input", UI_AGENT_TIER_WRITE},
	{"act", UI_AGENT_TIER_WRITE},           {"press", UI_AGENT_TIER_WRITE},          {"set_text", UI_AGENT_TIER_WRITE},
	{"run_command", UI_AGENT_TIER_WRITE},   {"keys", UI_AGENT_TIER_WRITE},           {"type_text", UI_AGENT_TIER_WRITE},
	{"resize_window", UI_AGENT_TIER_WRITE}, {"window_command", UI_AGENT_TIER_WRITE},
};

static void tool_status(void* ctx, ui_agent_call* call)
{
	(void)ctx;
	const ui_agent* agent = ui_agent_call_agent(call);
	const ui_agent_options* opts = ui_agent_get_options(agent);
	const iw3_app_state* app = iw3_app_state_get();
	ui_agent_result* r = ui_agent_call_result(call);
	txt_json_writer* jw = ui_agent_result_json(r);
	const size_t nwin = iw3_frame_is_open() ? 1u : 0u;

	uint8_t busy_text[1024];
	ld_string_buf busy = ld_string_buf_make(dd_slice_u8_make(busy_text, sizeof busy_text));

	const dd_string os_name = sys_os_name();

	char summary[256];
	const int sn = snprintf(summary, sizeof summary, "ImageWalker 3.0: %zu window%s", nwin, nwin == 1 ? "" : "s");
	if (sn > 0)
	{
		ui_agent_result_say(r, dd_string_make((const uint8_t*)summary, (size_t)sn));
	}

	txt_json_writer_object(jw);
	txt_json_writer_member_text(jw, iw3_cs("name"), iw3_cs("ImageWalker 3.0"));
	txt_json_writer_member_text(jw, iw3_cs("version"), iw3_cs("3.0.0"));
	txt_json_writer_member_text(jw, iw3_cs("os"), os_name);
	txt_json_writer_member_integer(jw, iw3_cs("windows"), (int64_t)nwin);

	txt_json_writer_key(jw, iw3_cs("busy"));
	if (iw3_frame_is_open() && (app->scanning || app->file_operation_active || iw3_view_items_loading() ||
	                            iw3_view_items_thumbnails_loading() || app->information_progress_active ||
	                            (iw3_frame_task_active() && iw3_mcp_task_busy())))
	{
		txt_json_writer_text(jw, iw3_cs("busy"));
	}
	else
	{
		txt_json_writer_text(jw, ld_string_buf_text(&busy));
	}

	txt_json_writer_member_text(jw, iw3_cs("profile"),
	                            app->profile_folder[0] != '\0' ? iw3_cs(app->profile_folder)
	                                                           : iw3_cs("the user's own"));
	if (iw3_frame_is_open())
	{
		txt_json_writer_member_text(jw, iw3_cs("folder"), app->folder);
		txt_json_writer_member_text(jw, iw3_cs("view"), iw3_mcp_view_name());
	}

	if (opts != NULL && opts->problem_count > 0)
	{
		txt_json_writer_key(jw, iw3_cs("problems"));
		txt_json_writer_array(jw);
		for (uint32_t i = 0; i < opts->problem_count; ++i)
		{
			txt_json_writer_text(jw, ui_agent_options_problem(opts, i));
		}
		txt_json_writer_end_array(jw);
	}

	txt_json_writer_key(jw, iw3_cs("withheld"));
	txt_json_writer_array(jw);
	for (size_t i = 0; i < sizeof iw3_withheld_list / sizeof iw3_withheld_list[0]; ++i)
	{
		const ui_agent_tier t = iw3_withheld_list[i].tier;
		if (opts == NULL || !ui_agent_allows(&opts->allow, t))
		{
			const dd_string tname = ui_agent_tier_name(t);
			char needs_buf[64];
			const int nn = snprintf(needs_buf, sizeof needs_buf, "-mcp-allow:%.*s", (int)tname.len,
			                        tname.p != NULL ? (const char*)tname.p : "");
			txt_json_writer_object(jw);
			txt_json_writer_member_text(jw, iw3_cs("tool"), iw3_cs(iw3_withheld_list[i].tool));
			txt_json_writer_member_text(jw, iw3_cs("needs"),
			                            nn > 0 ? dd_string_make((const uint8_t*)needs_buf, (size_t)nn)
			                                   : iw3_string_empty());
			txt_json_writer_end_object(jw);
		}
	}
	txt_json_writer_end_array(jw);
	txt_json_writer_end_object(jw);
}

static bool idle_ready(void* ctx)
{
	(void)ctx;
	const iw3_app_state* app = iw3_app_state_get();
	if (!iw3_frame_is_open())
	{
		return true;
	}
	if (app->scanning || app->file_operation_active || iw3_view_items_loading() ||
	    iw3_view_items_thumbnails_loading() || app->information_progress_active)
	{
		return false;
	}
	if (iw3_frame_task_active() && iw3_mcp_task_busy())
	{
		return false;
	}
	return iw3_mcp_window_caught_up();
}

static void idle_answer(void* ctx, bool ready, ui_agent_result* result)
{
	(void)ctx;
	write_full_ui_state(result, ready);
}

static void tool_wait_until_idle(void* ctx, ui_agent_call* call)
{
	(void)ctx;
	double timeout_ms_d = 10000.0;
	double num = 0.0;
	if (ui_agent_arg_number(call, iw3_cs("timeout_ms"), &num))
	{
		timeout_ms_d = num;
	}
	else if (ui_agent_arg_number(call, iw3_cs("timeout_s"), &num))
	{
		timeout_ms_d = num * 1000.0;
	}
	if (timeout_ms_d < 0.0)
	{
		timeout_ms_d = 0.0;
	}
	if (timeout_ms_d > 600000.0)
	{
		timeout_ms_d = 600000.0;
	}
	double quiet_ms_d = 50.0;
	if (ui_agent_arg_number(call, iw3_cs("quiet_ms"), &quiet_ms_d))
	{
		if (quiet_ms_d < 0.0)
		{
			quiet_ms_d = 0.0;
		}
	}
	ui_agent_call_answer_when(call, idle_ready, NULL, (uint32_t)quiet_ms_d, (uint32_t)timeout_ms_d, false, idle_answer,
	                          NULL);
}

/* ---- ui_state, command_list, command_run --------------------------------------------------------------------- */

static void tool_ui_state(void* ctx, ui_agent_call* call)
{
	(void)ctx;
	iw3_commands_update_state();
	write_full_ui_state(ui_agent_call_result(call), idle_ready(NULL));
}

static void tool_command_list(void* ctx, ui_agent_call* call)
{
	(void)ctx;
	iw3_commands_update_state();
	const ui_app_def* def = iw3_ui_app();
	ui_agent_result* r = ui_agent_call_result(call);
	txt_json_writer* jw = ui_agent_result_json(r);
	txt_json_writer_object(jw);
	txt_json_writer_key(jw, iw3_cs("commands"));
	txt_json_writer_array(jw);
	for (uint32_t i = 0; i < def->command_count; ++i)
	{
		const ui_command* c = &def->commands[i];
		if (c->id == 0 || c->name.len == 0)
		{
			continue;
		}
		const iw3_command cmd = (iw3_command)c->id;
		const ui_agent_tier tier = iw3_mcp_command_tier(cmd, NULL);
		const dd_string tname = ui_agent_tier_name(tier);
		txt_json_writer_object(jw);
		txt_json_writer_member_text(jw, iw3_cs("name"), c->name);
		txt_json_writer_member_text(jw, iw3_cs("text"), c->text);
		txt_json_writer_member_boolean(jw, iw3_cs("enabled"), iw3_command_enabled(cmd));
		txt_json_writer_member_boolean(jw, iw3_cs("checked"), iw3_command_checked(cmd));
		txt_json_writer_member_boolean(jw, iw3_cs("visible"), iw3_command_visible(cmd));
		txt_json_writer_member_text(jw, iw3_cs("tier"), tname.len != 0 ? tname : iw3_cs("read"));
		txt_json_writer_end_object(jw);
	}
	txt_json_writer_end_array(jw);
	txt_json_writer_end_object(jw);
}

static bool command_run_ready(void* ctx)
{
	(void)ctx;
	return idle_ready(NULL);
}

static void command_run_answer(void* ctx, bool ready, ui_agent_result* result)
{
	(void)ctx;
	write_full_ui_state(result, ready);
}

static void tool_command_run(void* ctx, ui_agent_call* call)
{
	(void)ctx;
	const dd_string name = ui_agent_arg_text(call, iw3_cs("command"), iw3_string_empty());
	if (txt_icmp(name, iw3_cs("appearance_light")) == 0 || txt_icmp(name, iw3_cs("appearance_dark")) == 0 ||
	    txt_icmp(name, iw3_cs("appearance_system")) == 0)
	{
		if (iw3_mcp_refused_while_modal(call))
		{
			return;
		}
		const iw3_appearance ap = txt_icmp(name, iw3_cs("appearance_light")) == 0
		                              ? IW3_APPEARANCE_LIGHT
		                              : (txt_icmp(name, iw3_cs("appearance_dark")) == 0 ? IW3_APPEARANCE_DARK
		                                                                                : IW3_APPEARANCE_SYSTEM);
		iw3_frame_set_appearance(ap);
		const uint32_t timeout_ms = (uint32_t)(iw3_mcp_wait_seconds(call) * 1000.0);
		ui_agent_call_answer_when(call, command_run_ready, NULL, IW3_CAUGHT_UP_QUIET_MS, timeout_ms, true,
		                          command_run_answer, NULL);
		return;
	}
	const iw3_command cmd = iw3_command_from_name(name);
	if (cmd == IW3_CMD_NONE)
	{
		ui_agent_result_fail(ui_agent_call_result(call), iw3_cs("Unknown command"));
		return;
	}

	const ui_agent_options* opts = ui_agent_get_options(ui_agent_call_agent(call));
	dd_string why = iw3_string_empty();
	const ui_agent_tier need = iw3_mcp_command_tier(cmd, &why);
	if (opts == NULL || !ui_agent_allows(&opts->allow, need))
	{
		const dd_string tname = ui_agent_tier_name(need);
		char msg[512];
		const int n = snprintf(msg, sizeof msg, "Command %.*s requires %.*s permission (-mcp-allow:%.*s)%s%.*s",
		                       (int)name.len, (const char*)name.p, (int)tname.len,
		                       tname.p != NULL ? (const char*)tname.p : "refused", (int)tname.len,
		                       tname.p != NULL ? (const char*)tname.p : "", why.len != 0 ? ": " : "", (int)why.len,
		                       why.p != NULL ? (const char*)why.p : "");
		ui_agent_result_fail(ui_agent_call_result(call), n > 0 ? dd_string_make((const uint8_t*)msg, (size_t)n)
		                                                       : iw3_cs("Command refused by session tier"));
		return;
	}

	if (iw3_mcp_refused_while_modal(call))
	{
		return;
	}

	iw3_commands_update_state();
	if (!iw3_command_enabled(cmd))
	{
		const dd_string reason = iw3_command_disabled_reason(cmd);
		ui_agent_result_fail(ui_agent_call_result(call),
		                     reason.len != 0 ? reason : iw3_cs("Command is currently disabled"));
		return;
	}

	double item_num = 0.0;
	const uint64_t item = ui_agent_arg_number(call, iw3_cs("item"), &item_num) && item_num > 0.0 ? (uint64_t)item_num
	                                                                                             : 0u;
	ui_window* window = iw3_frame_window();
	if (window != NULL)
	{
		ui_window_set_agent_tiers(window, tiers_mask_from_options(opts));
	}
	(void)iw3_commands_run(cmd, item);

	const uint32_t timeout_ms = (uint32_t)(iw3_mcp_wait_seconds(call) * 1000.0);
	ui_agent_call_answer_when(call, command_run_ready, NULL, IW3_CAUGHT_UP_QUIET_MS, timeout_ms, true,
	                          command_run_answer, NULL);
}

/* ---- ui_controls, ui_act, ui_input --------------------------------------------------------------------------- */

static dd_string control_label_for_node(const ui_snapshot* snap, const ui_snapshot_node* n, uint32_t title_idx,
                                        uint32_t status_idx, uint32_t mode_idx)
{
	if (n->view == title_idx && n->id == IW3_TITLE_MENU)
	{
		return iw3_cs("Settings and more");
	}
	if (n->view == status_idx)
	{
		if (n->id == IW3_STATUS_TOOLS)
		{
			return iw3_cs("Tools");
		}
		if (n->id == IW3_STATUS_PLAYBACK)
		{
			return iw3_cs("Playback");
		}
		if (n->id == IW3_STATUS_OPEN_WITH)
		{
			return iw3_cs("Open with");
		}
		if (n->id == IW3_STATUS_SORT)
		{
			return iw3_cs("Sort");
		}
	}
	if (n->view == mode_idx &&
	    (n->role == UI_ROLE_BUTTON || n->role == UI_ROLE_TOGGLE_BUTTON || n->role == UI_ROLE_MENU_BUTTON))
	{
		const dd_string cap = iw3_mode_bar_button_caption(n->id, n->key);
		if (cap.len != 0)
		{
			return cap;
		}
	}
	return ui_snapshot_string(snap, n->name);
}

static const char* task_kind_name(uint32_t role)
{
	switch (role)
	{
	case UI_ROLE_SLIDER: return "slider";
	case UI_ROLE_CHECK_BOX: return "check";
	case UI_ROLE_RADIO: return "radio";
	case UI_ROLE_EDIT:
	case UI_ROLE_SPIN_BOX: return "edit";
	case UI_ROLE_COMBO_BOX: return "choice";
	case UI_ROLE_BUTTON:
	case UI_ROLE_TOGGLE_BUTTON:
	case UI_ROLE_LINK: return "button";
	default: return NULL;
	}
}

static dd_string build_control_id(const ui_snapshot* snap, const ui_snapshot_node* n, dd_slice_u8 buf, bool crumb_menu,
                                  uint32_t title_idx, uint32_t status_idx, uint32_t mode_idx, uint32_t tree_idx,
                                  uint32_t task_idx, uint32_t items_idx)
{
	const dd_string label = control_label_for_node(snap, n, title_idx, status_idx, mode_idx);
	if (label.len == 0)
	{
		return iw3_string_empty();
	}
	const char* scope = NULL;
	const char* kind = NULL;
	if (n->view == title_idx)
	{
		scope = "title";
		if (n->id == IW3_TITLE_ADDRESS && n->role == UI_ROLE_BUTTON)
		{
			kind = crumb_menu ? "crumb-menu" : "crumb";
		}
		else if (n->role == UI_ROLE_BUTTON || n->role == UI_ROLE_TOGGLE_BUTTON || n->role == UI_ROLE_MENU_BUTTON)
		{
			kind = "button";
		}
	}
	else if (n->view == mode_idx)
	{
		scope = "mode";
		if (n->role == UI_ROLE_BUTTON || n->role == UI_ROLE_TOGGLE_BUTTON || n->role == UI_ROLE_MENU_BUTTON)
		{
			kind = "button";
		}
	}
	else if (n->view == status_idx)
	{
		scope = "status";
		if (n->role == UI_ROLE_SLIDER)
		{
			kind = "slider";
		}
		else if (n->role == UI_ROLE_BUTTON || n->role == UI_ROLE_TOGGLE_BUTTON || n->role == UI_ROLE_MENU_BUTTON)
		{
			kind = "button";
		}
	}
	else if (task_idx != UINT32_MAX && n->view == task_idx)
	{
		scope = "task";
		kind = task_kind_name(n->role);
	}
	else if (n->view == tree_idx && n->role == UI_ROLE_TREE_ITEM)
	{
		scope = "tree";
		kind = "folder";
	}
	else if (items_idx != UINT32_MAX && n->view == items_idx &&
	         (n->role == UI_ROLE_LIST_ITEM || n->role == UI_ROLE_BUTTON || n->role == UI_ROLE_TOGGLE_BUTTON ||
	          n->role == UI_ROLE_SLIDER))
	{
		scope = "canvas";
		kind = n->role == UI_ROLE_SLIDER ? "slider" : (n->role == UI_ROLE_LIST_ITEM ? "item" : "button");
	}
	if (scope == NULL || kind == NULL)
	{
		return iw3_string_empty();
	}
	const int len = snprintf((char*)buf.p, buf.len, "%s/%s/%.*s", scope, kind, (int)label.len, (const char*)label.p);
	return len > 0 && (size_t)len < buf.len ? dd_string_make(buf.p, (size_t)len) : iw3_string_empty();
}

static void get_view_indices(uint32_t* title_idx, uint32_t* status_idx, uint32_t* mode_idx, uint32_t* tree_idx,
                             uint32_t* task_idx, uint32_t* items_idx)
{
	const iw3_app_state* app = iw3_app_state_get();
	*title_idx = iw3_toolbar_title_view()->index;
	*status_idx = iw3_toolbar_status_view()->index;
	*mode_idx = iw3_mode_bar_view()->index;
	*tree_idx = iw3_folder_tree_view()->index;
	*items_idx = iw3_view_items_ops.view()->index;
	*task_idx = UINT32_MAX;
	if (iw3_frame_task_active())
	{
		const iw3_view_ops* ops = iw3_frame_view_ops(app->active_view);
		if (ops != NULL && ops->view != NULL)
		{
			*task_idx = ops->view()->index;
		}
	}
}

static void tool_ui_controls(void* ctx, ui_agent_call* call)
{
	(void)ctx;
	ui_window* window = iw3_frame_window();
	if (window == NULL)
	{
		ui_agent_result_fail(ui_agent_call_result(call), iw3_cs("Window is not open"));
		return;
	}
	const dd_string scope_filter = ui_agent_arg_text(call, iw3_cs("scope"), iw3_string_empty());
	dd_pack pack = dd_pack_alloc(iw3_alloc());
	const ui_snapshot* snap = NULL;
	if (ui_window_snapshot(window, &pack, &snap) != DD_OK || snap == NULL)
	{
		ui_agent_result_fail(ui_agent_call_result(call), iw3_cs("Could not read window snapshot"));
		return;
	}

	uint32_t title_idx, status_idx, mode_idx, tree_idx, task_idx, items_idx;
	get_view_indices(&title_idx, &status_idx, &mode_idx, &tree_idx, &task_idx, &items_idx);

	txt_json_writer* jw = ui_agent_result_json(ui_agent_call_result(call));
	txt_json_writer_object(jw);
	txt_json_writer_key(jw, iw3_cs("controls"));
	txt_json_writer_array(jw);

	const ui_snapshot_node_list nodes = ui_snapshot_nodes(snap);
	for (size_t i = 0; i < nodes.len; ++i)
	{
		const ui_snapshot_node* n = &nodes.p[i];
		uint8_t id_buf[512];
		const dd_string cid = build_control_id(snap, n, dd_slice_of(id_buf, sizeof id_buf), false, title_idx,
		                                       status_idx, mode_idx, tree_idx, task_idx, items_idx);
		if (cid.len != 0)
		{
			if (scope_filter.len == 0 || txt_str_starts(cid, scope_filter))
			{
				txt_json_writer_object(jw);
				txt_json_writer_member_text(jw, iw3_cs("id"), cid);
				txt_json_writer_member_text(jw, iw3_cs("name"),
				                            control_label_for_node(snap, n, title_idx, status_idx, mode_idx));
				txt_json_writer_member_boolean(jw, iw3_cs("enabled"), (n->state & UI_STATE_DISABLED) == 0);
				txt_json_writer_end_object(jw);
			}
			if (n->view == title_idx && n->id == IW3_TITLE_ADDRESS && n->role == UI_ROLE_BUTTON &&
			    (n->state & UI_STATE_EXPANDABLE) != 0)
			{
				uint8_t mid_buf[512];
				const dd_string mid = build_control_id(snap, n, dd_slice_of(mid_buf, sizeof mid_buf), true, title_idx,
				                                       status_idx, mode_idx, tree_idx, task_idx, items_idx);
				if (mid.len != 0 && (scope_filter.len == 0 || txt_str_starts(mid, scope_filter)))
				{
					txt_json_writer_object(jw);
					txt_json_writer_member_text(jw, iw3_cs("id"), mid);
					txt_json_writer_member_text(jw, iw3_cs("name"), ui_snapshot_string(snap, n->name));
					txt_json_writer_member_boolean(jw, iw3_cs("enabled"), (n->state & UI_STATE_DISABLED) == 0);
					txt_json_writer_end_object(jw);
				}
			}
		}
	}

	txt_json_writer_end_array(jw);
	txt_json_writer_end_object(jw);

	if (pack.allocated)
	{
		dd_block_free(&snap->block, iw3_alloc());
	}
}

static void ui_act_answer(void* ctx, bool ready, ui_agent_result* result)
{
	(void)ctx;
	write_full_ui_state(result, ready);
}

static void tool_ui_act(void* ctx, ui_agent_call* call)
{
	(void)ctx;
	ui_window* window = iw3_frame_window();
	if (window == NULL)
	{
		ui_agent_result_fail(ui_agent_call_result(call), iw3_cs("Window is not open"));
		return;
	}
	const dd_string target_id = ui_agent_arg_text(call, iw3_cs("id"), iw3_string_empty());
	dd_pack pack = dd_pack_alloc(iw3_alloc());
	const ui_snapshot* snap = NULL;
	if (ui_window_snapshot(window, &pack, &snap) != DD_OK || snap == NULL)
	{
		ui_agent_result_fail(ui_agent_call_result(call), iw3_cs("Could not read window snapshot"));
		return;
	}

	uint32_t title_idx, status_idx, mode_idx, tree_idx, task_idx, items_idx;
	get_view_indices(&title_idx, &status_idx, &mode_idx, &tree_idx, &task_idx, &items_idx);

	const ui_snapshot_node_list nodes = ui_snapshot_nodes(snap);
	ui_action act;
	memset(&act, 0, sizeof act);
	bool found = false;
	for (size_t i = 0; i < nodes.len; ++i)
	{
		const ui_snapshot_node* n = &nodes.p[i];
		for (int pass = 0; pass < 2; ++pass)
		{
			const bool is_crumb_menu = pass == 1;
			if (is_crumb_menu && !(n->view == title_idx && n->id == IW3_TITLE_ADDRESS && n->role == UI_ROLE_BUTTON &&
			                       (n->state & UI_STATE_EXPANDABLE) != 0))
			{
				continue;
			}
			uint8_t id_buf[512];
			const dd_string cid = build_control_id(snap, n, dd_slice_of(id_buf, sizeof id_buf), is_crumb_menu,
			                                       title_idx, status_idx, mode_idx, tree_idx, task_idx, items_idx);
			if (cid.len != 0 && txt_icmp(cid, target_id) == 0)
			{
				act.via = UI_VIA_AGENT;
				act.view = n->view;
				act.id = n->id;
				act.key = n->key;
				act.kind = is_crumb_menu ? (uint16_t)UI_DO_EXPAND : (uint16_t)UI_DO_PRESS;
				found = true;
				break;
			}
		}
		if (found)
		{
			break;
		}
	}

	if (pack.allocated)
	{
		dd_block_free(&snap->block, iw3_alloc());
	}

	if (!found)
	{
		ui_agent_result_fail(ui_agent_call_result(call), iw3_cs("Control not found"));
		return;
	}

	const ui_agent_options* opts = ui_agent_get_options(ui_agent_call_agent(call));
	ui_window_set_agent_tiers(window, tiers_mask_from_options(opts));
	const dd_status st = ui_window_act(window, &act);
	if (st != DD_OK)
	{
		ui_agent_result_fail(ui_agent_call_result(call), dd_status_name(st));
		return;
	}

	const uint32_t timeout_ms = (uint32_t)(iw3_mcp_wait_seconds(call) * 1000.0);
	ui_agent_call_answer_when(call, command_run_ready, NULL, IW3_CAUGHT_UP_QUIET_MS, timeout_ms, true, ui_act_answer,
	                          NULL);
}

static void tool_ui_input(void* ctx, ui_agent_call* call)
{
	(void)ctx;
	ui_window* window = iw3_frame_window();
	if (window == NULL)
	{
		ui_agent_result_fail(ui_agent_call_result(call), iw3_cs("Window is not open"));
		return;
	}
	const ui_agent_options* opts = ui_agent_get_options(ui_agent_call_agent(call));
	ui_window_set_agent_tiers(window, tiers_mask_from_options(opts));

	dd_string keys[32];
	const size_t kcount = ui_agent_arg_texts(call, iw3_cs("keys"), (dd_slice_string){keys, 32});
	for (size_t i = 0; i < kcount; ++i)
	{
		uint16_t key = 0;
		uint16_t mods = 0;
		if (ui_agent_parse_key_chord(keys[i], &key, &mods))
		{
			ui_input in = {0};
			in.via = UI_VIA_AGENT;
			in.kind = UI_IN_KEY_DOWN;
			in.key = key;
			in.mods = mods;
			(void)ui_window_input(window, &in);
			in.kind = UI_IN_KEY_UP;
			(void)ui_window_input(window, &in);
		}
	}

	const dd_string text = ui_agent_arg_text(call, iw3_cs("text"), iw3_string_empty());
	if (text.len != 0)
	{
		ui_input in = {0};
		in.via = UI_VIA_AGENT;
		in.kind = UI_IN_TEXT;
		in.text = text;
		(void)ui_window_input(window, &in);
	}

	const dd_string steps = ui_agent_arg_text(call, iw3_cs("steps"), iw3_string_empty());
	if (steps.len != 0)
	{
		ui_window* target_win = window;
		uint64_t target_id = IW3_WINDOW_MAIN;
		ld_pointf pt = {0.0f, 0.0f};
		size_t pos = 0;
		while (pos < steps.len)
		{
			size_t end = pos;
			while (end < steps.len && steps.p[end] != '\n' && steps.p[end] != '\r')
			{
				++end;
			}
			const dd_string line = dd_string_make(steps.p + pos, end - pos);
			pos = end;
			while (pos < steps.len && (steps.p[pos] == '\n' || steps.p[pos] == '\r'))
			{
				++pos;
			}
			if (line.len == 0)
			{
				continue;
			}
			if (txt_str_starts(line, iw3_cs("point presentation ")) || txt_str_starts(line, iw3_cs("point at ")))
			{
				const bool pres = txt_str_starts(line, iw3_cs("point presentation "));
				target_id = pres ? IW3_WINDOW_OTHER_SCREEN : IW3_WINDOW_MAIN;
				ui_window* w2 = pf_window_ui(target_id);
				if (w2 != NULL)
				{
					target_win = w2;
				}
				pf_window_info wi = {0};
				if (pf_window_get(target_id, &wi) == DD_OK)
				{
					const size_t skip = pres ? 19u : 9u;
					double fx = 0.5;
					double fy = 0.5;
					if (parse_two_doubles(dd_string_make(line.p + skip, line.len - skip), &fx, &fy))
					{
						pt.x = (float)(fx * (double)wi.size.width);
						pt.y = (float)(fy * (double)wi.size.height);
						ui_input in = {0};
						in.via = UI_VIA_AGENT;
						in.kind = UI_IN_POINTER_MOVE;
						in.at = pt;
						(void)ui_window_input(target_win, &in);
					}
				}
			}
			else if (txt_str_starts(line, iw3_cs("drag at ")))
			{
				pf_window_info wi = {0};
				if (pf_window_get(target_id, &wi) == DD_OK)
				{
					double fx = 0.5;
					double fy = 0.5;
					if (parse_two_doubles(dd_string_make(line.p + 8u, line.len - 8u), &fx, &fy))
					{
						ui_input down = {.via = UI_VIA_AGENT,
						                 .kind = UI_IN_POINTER_DOWN,
						                 .at = pt,
						                 .button = UI_POINTER_LEFT,
						                 .clicks = 1};
						(void)ui_window_input(target_win, &down);
						pt.x = (float)(fx * (double)wi.size.width);
						pt.y = (float)(fy * (double)wi.size.height);
						ui_input mv = {.via = UI_VIA_AGENT, .kind = UI_IN_POINTER_MOVE, .at = pt};
						(void)ui_window_input(target_win, &mv);
						ui_input up = {.via = UI_VIA_AGENT,
						               .kind = UI_IN_POINTER_UP,
						               .at = pt,
						               .button = UI_POINTER_LEFT};
						(void)ui_window_input(target_win, &up);
					}
				}
			}
			else if (txt_str_starts(line, iw3_cs("wheel ")))
			{
				dd_string dir = iw3_string_empty();
				double n = 1.0;
				if (parse_word_and_opt_double(dd_string_make(line.p + 6u, line.len - 6u), &dir, &n))
				{
					const float sign = txt_icmp(dir, iw3_cs("down")) == 0 ? -1.0f : 1.0f;
					ui_input wh = {.via = UI_VIA_AGENT,
					               .kind = UI_IN_WHEEL,
					               .at = pt,
					               .mods = target_id == IW3_WINDOW_OTHER_SCREEN ? (uint16_t)UI_MOD_CTRL : 0u,
					               .delta = {0.0f, -sign * (float)n * 48.0f}};
					(void)ui_window_input(target_win, &wh);
				}
			}
			else if (txt_icmp(line, iw3_cs("double-click")) == 0 || txt_icmp(line, iw3_cs("click")) == 0)
			{
				/* A double-click arrives as the platform delivers one: a click, then a second press counting two. */
				const uint16_t clicks = txt_icmp(line, iw3_cs("double-click")) == 0 ? 2u : 1u;
				for (uint16_t click = 1u; click <= clicks; ++click)
				{
					ui_input down = {.via = UI_VIA_AGENT,
					                 .kind = UI_IN_POINTER_DOWN,
					                 .at = pt,
					                 .button = UI_POINTER_LEFT,
					                 .clicks = click};
					(void)ui_window_input(target_win, &down);
					ui_input up = {.via = UI_VIA_AGENT, .kind = UI_IN_POINTER_UP, .at = pt, .button = UI_POINTER_LEFT};
					(void)ui_window_input(target_win, &up);
				}
			}
		}
	}

	const uint32_t timeout_ms = (uint32_t)(iw3_mcp_wait_seconds(call) * 1000.0);
	ui_agent_call_answer_when(call, command_run_ready, NULL, IW3_SETTLED_QUIET_MS, timeout_ms, true, command_run_answer,
	                          NULL);
}

/* ---- dialog_respond & menu_respond --------------------------------------------------------------------------- */

static void tool_dialog_respond(void* ctx, ui_agent_call* call)
{
	(void)ctx;
	ui_window* window = iw3_frame_window();
	if (window == NULL)
	{
		ui_agent_result_fail(ui_agent_call_result(call), iw3_cs("Window is not open"));
		return;
	}
	const bool cancel = ui_agent_arg_flag(call, iw3_cs("cancel"), false);
	const dd_string button = ui_agent_arg_text(call, iw3_cs("button"), iw3_string_empty());
	const dd_string choose = ui_agent_arg_text(call, iw3_cs("choose"), iw3_string_empty());
	const dd_string fields_json = ui_agent_arg_json(call, iw3_cs("fields"));

	const ui_agent_options* opts = ui_agent_get_options(ui_agent_call_agent(call));
	if (!cancel && (opts == NULL || !ui_agent_allows(&opts->allow, UI_AGENT_TIER_WRITE)))
	{
		ui_agent_result_fail(ui_agent_call_result(call),
		                     iw3_cs("Responding to a dialog requires write permission (-mcp-allow:write)"));
		return;
	}

	dd_pack pack = dd_pack_alloc(iw3_alloc());
	const ui_snapshot* snap = NULL;
	if (ui_window_snapshot(window, &pack, &snap) != DD_OK || snap == NULL)
	{
		ui_agent_result_fail(ui_agent_call_result(call), iw3_cs("Could not read window snapshot"));
		return;
	}

	const ui_snapshot_node_list nodes = ui_snapshot_nodes(snap);
	size_t modal_root = SIZE_MAX;
	for (size_t i = 0; i < nodes.len; ++i)
	{
		if ((nodes.p[i].state & UI_STATE_MODAL) != 0 &&
		    (nodes.p[i].parent == UINT32_MAX || (nodes.p[nodes.p[i].parent].state & UI_STATE_MODAL) == 0))
		{
			modal_root = i;
			break;
		}
	}

	if (modal_root == SIZE_MAX)
	{
		if (pack.allocated)
		{
			dd_block_free(&snap->block, iw3_alloc());
		}
		ui_agent_result_fail(ui_agent_call_result(call), iw3_cs("No dialog is open"));
		return;
	}

	ui_window_set_agent_tiers(window, tiers_mask_from_options(opts));
	bool acted = false;

	if (cancel)
	{
		for (size_t j = modal_root + 1; j < nodes.len; ++j)
		{
			if (!node_in_subtree(nodes, modal_root, j))
			{
				continue;
			}
			const ui_snapshot_node* c = &nodes.p[j];
			if (c->role == UI_ROLE_BUTTON)
			{
				const dd_string bname = ui_snapshot_string(snap, c->name);
				if (txt_icmp(bname, iw3_cs("Cancel")) == 0 || txt_icmp(bname, iw3_cs("Close")) == 0)
				{
					ui_action act = {.via = UI_VIA_AGENT, .view = c->view, .id = c->id, .kind = UI_DO_PRESS};
					acted = ui_window_act(window, &act) == DD_OK;
					break;
				}
			}
		}
		if (!acted)
		{
			ui_input esc = {.via = UI_VIA_AGENT, .kind = UI_IN_KEY_DOWN, .key = UI_KEY_ESCAPE};
			(void)ui_window_input(window, &esc);
			esc.kind = UI_IN_KEY_UP;
			(void)ui_window_input(window, &esc);
			acted = true;
		}
	}
	else
	{
		if (fields_json.len != 0)
		{
			txt_json_reader jr;
			txt_json_reader_init(&jr, fields_json);
			txt_json_token tok;
			uint8_t key_buf[256];
			dd_string cur_key = iw3_string_empty();
			while (txt_json_read(&jr, &tok, NULL) == DD_OK && tok.kind != TXT_JSON_TOKEN_END)
			{
				if (tok.kind == TXT_JSON_TOKEN_KEY)
				{
					size_t klen = 0;
					if (txt_json_token_text(&tok, dd_slice_of(key_buf, sizeof key_buf), &klen) == DD_OK)
					{
						cur_key = dd_string_make(key_buf, klen);
					}
				}
				else if (tok.kind == TXT_JSON_TOKEN_STRING && cur_key.len != 0)
				{
					uint8_t val_buf[1024];
					size_t vlen = 0;
					if (txt_json_token_text(&tok, dd_slice_of(val_buf, sizeof val_buf), &vlen) == DD_OK)
					{
						const dd_string val = dd_string_make(val_buf, vlen);
						for (size_t j = modal_root + 1; j < nodes.len && node_in_subtree(nodes, modal_root, j); ++j)
						{
							const ui_snapshot_node* c = &nodes.p[j];
							if (c->role == UI_ROLE_EDIT || c->role == UI_ROLE_SPIN_BOX || c->role == UI_ROLE_COMBO_BOX)
							{
								const dd_string fname = ui_snapshot_string(snap, c->name);
								const ui_view* dialog = iw3_dialog_current();
								const ui_def* field = dialog != NULL && dialog->surface == c->surface
								                          ? ui_def_find(dialog, c->id)
								                          : NULL;
								const bool search = field != NULL && field->kind == UI_EDIT &&
								                    field->style == UI_EDIT_SEARCH;
								if (txt_icmp(fname, cur_key) == 0 ||
								    ((fname.len == 0 || search) && txt_icmp(cur_key, iw3_cs("Search")) == 0))
								{
									ui_action act = {.via = UI_VIA_AGENT,
									                 .view = c->view,
									                 .id = c->id,
									                 .kind = UI_DO_SET_TEXT,
									                 .text = val};
									acted = ui_window_act(window, &act) == DD_OK;
									break;
								}
							}
						}
					}
					cur_key = iw3_string_empty();
				}
			}
		}

		if (choose.len != 0)
		{
			for (size_t j = modal_root + 1; j < nodes.len; ++j)
			{
				if (!node_in_subtree(nodes, modal_root, j))
				{
					continue;
				}
				const ui_snapshot_node* c = &nodes.p[j];
				if (c->role == UI_ROLE_LIST_ITEM || c->role == UI_ROLE_ROW || c->role == UI_ROLE_TREE_ITEM)
				{
					const dd_string rname = ui_snapshot_string(snap, c->name);
					const dd_string fpath = iw3_folder_search_row_path(c->key);
					if (txt_icmp(rname, choose) == 0 || (fpath.len != 0 && txt_icmp(fpath, choose) == 0))
					{
						ui_action act = {.via = UI_VIA_AGENT,
						                 .view = c->view,
						                 .id = c->id,
						                 .key = c->key,
						                 .kind = UI_DO_OPEN};
						acted = ui_window_act(window, &act) == DD_OK;
						break;
					}
				}
			}
		}

		if (button.len != 0)
		{
			for (size_t j = modal_root + 1; j < nodes.len; ++j)
			{
				if (!node_in_subtree(nodes, modal_root, j))
				{
					continue;
				}
				const ui_snapshot_node* c = &nodes.p[j];
				if (c->role == UI_ROLE_BUTTON || c->role == UI_ROLE_TOGGLE_BUTTON)
				{
					const dd_string bname = ui_snapshot_string(snap, c->name);
					if (txt_icmp(bname, button) == 0)
					{
						ui_action act = {.via = UI_VIA_AGENT, .view = c->view, .id = c->id, .kind = UI_DO_PRESS};
						acted = ui_window_act(window, &act) == DD_OK;
						break;
					}
				}
			}
		}
	}

	if (pack.allocated)
	{
		dd_block_free(&snap->block, iw3_alloc());
	}

	if (!acted)
	{
		ui_agent_result_fail(ui_agent_call_result(call), iw3_cs("Dialog control not found"));
		return;
	}

	const bool interruptible = choose.len == 0;
	const uint32_t timeout_ms = (uint32_t)(iw3_mcp_wait_seconds(call) * 1000.0);
	ui_agent_call_answer_when(call, command_run_ready, NULL, IW3_CAUGHT_UP_QUIET_MS, timeout_ms, interruptible,
	                          command_run_answer, NULL);
}

static void tool_menu_respond(void* ctx, ui_agent_call* call)
{
	(void)ctx;
	ui_window* window = iw3_frame_window();
	if (window == NULL)
	{
		ui_agent_result_fail(ui_agent_call_result(call), iw3_cs("Window is not open"));
		return;
	}
	const bool cancel = ui_agent_arg_flag(call, iw3_cs("cancel"), false);
	const dd_string choose = ui_agent_arg_text(call, iw3_cs("choose"), iw3_string_empty());
	const ui_agent_options* opts = ui_agent_get_options(ui_agent_call_agent(call));
	ui_window_set_agent_tiers(window, tiers_mask_from_options(opts));

	if (cancel)
	{
		ui_input esc = {.via = UI_VIA_AGENT, .kind = UI_IN_KEY_DOWN, .key = UI_KEY_ESCAPE};
		(void)ui_window_input(window, &esc);
		esc.kind = UI_IN_KEY_UP;
		(void)ui_window_input(window, &esc);
		(void)pf_pump(10);
		write_full_ui_state(ui_agent_call_result(call), true);
		return;
	}

	dd_string segs[8];
	size_t seg_count = 0;
	size_t pos = 0;
	while (pos < choose.len && seg_count < 8)
	{
		size_t next = choose.len;
		for (size_t k = pos; k + 3 <= choose.len; ++k)
		{
			if (choose.p[k] == ' ' && choose.p[k + 1] == '>' && choose.p[k + 2] == ' ')
			{
				next = k;
				break;
			}
		}
		segs[seg_count++] = dd_string_make(choose.p + pos, next - pos);
		pos = next < choose.len ? next + 3 : choose.len;
	}

	bool acted = false;
	for (size_t s = 0; s < seg_count; ++s)
	{
		dd_pack pack = dd_pack_alloc(iw3_alloc());
		const ui_snapshot* snap = NULL;
		if (ui_window_snapshot(window, &pack, &snap) != DD_OK || snap == NULL)
		{
			acted = false;
			break;
		}
		const ui_snapshot_node_list nodes = ui_snapshot_nodes(snap);
		size_t last_menu = SIZE_MAX;
		for (size_t i = 0; i < nodes.len; ++i)
		{
			if (nodes.p[i].surface != 0 && nodes.p[i].role == UI_ROLE_MENU)
			{
				last_menu = i;
			}
		}
		bool step_ok = false;
		if (last_menu != SIZE_MAX)
		{
			for (size_t j = last_menu + 1; j < nodes.len && node_in_subtree(nodes, last_menu, j); ++j)
			{
				const ui_snapshot_node* c = &nodes.p[j];
				if (c->role == UI_ROLE_MENU_ITEM || c->role == UI_ROLE_BUTTON)
				{
					const dd_string rtext = ui_snapshot_string(snap, c->name);
					if (txt_icmp(rtext, segs[s]) == 0)
					{
						ui_action act = {.via = UI_VIA_AGENT,
						                 .view = c->view,
						                 .id = c->id,
						                 .key = c->key,
						                 .kind = UI_DO_PRESS};
						step_ok = ui_window_act(window, &act) == DD_OK;
						break;
					}
				}
			}
		}
		if (pack.allocated)
		{
			dd_block_free(&snap->block, iw3_alloc());
		}
		if (!step_ok)
		{
			acted = false;
			break;
		}
		acted = true;
		if (s + 1 < seg_count)
		{
			(void)pf_pump(10);
		}
	}

	if (!acted)
	{
		ui_agent_result_fail(ui_agent_call_result(call), iw3_cs("Menu row not found or refused"));
		return;
	}

	const uint32_t timeout_ms = (uint32_t)(iw3_mcp_wait_seconds(call) * 1000.0);
	ui_agent_call_answer_when(call, command_run_ready, NULL, IW3_CAUGHT_UP_QUIET_MS, timeout_ms, true,
	                          command_run_answer, NULL);
}

static void tool_screenshot(void* ctx, ui_agent_call* call)
{
	(void)ctx;
	const ui_agent_options* opts = ui_agent_get_options(ui_agent_call_agent(call));
	const dd_string path = ui_agent_arg_text(call, iw3_cs("path"), iw3_string_empty());
	const bool overwrite = ui_agent_arg_flag(call, iw3_cs("overwrite"), false);
	double max_size_d = 0.0;
	const bool has_max = ui_agent_arg_number(call, iw3_cs("max_size"), &max_size_d) && max_size_d >= 1.0;

	if (path.len != 0)
	{
		if (opts == NULL || !ui_agent_allows(&opts->allow, UI_AGENT_TIER_WRITE))
		{
			ui_agent_result_fail(ui_agent_call_result(call),
			                     iw3_cs("Saving a screenshot to a file requires write permission (-mcp-allow:write)"));
			return;
		}
		if (!overwrite)
		{
			sys_path_state ps = {0};
			if (sys_path_state_get(path, &ps, NULL) == DD_OK && ps.presence != SYS_PRESENCE_NOT_FOUND)
			{
				ui_agent_result_fail(ui_agent_call_result(call), iw3_cs("File already exists; pass overwrite=true"));
				return;
			}
		}
	}

	double win_d = 0.0;
	const uint64_t win_key = (ui_agent_arg_number(call, iw3_cs("window"), &win_d) && win_d >= 1.0)
	                             ? IW3_WINDOW_OTHER_SCREEN
	                             : IW3_WINDOW_MAIN;
	pf_window_info winfo = {0};
	if (pf_window_get(win_key, &winfo) != DD_OK || winfo.size.width <= 0 || winfo.size.height <= 0)
	{
		ui_agent_result_fail(ui_agent_call_result(call), iw3_cs("Window is not open"));
		return;
	}

	dd_arena* scratch = iw3_mcp_scratch();
	const dd_arena_mark mark = dd_arena_save(scratch);
	const size_t stride = (size_t)winfo.size.width * 4u;
	const size_t px_bytes = stride * (size_t)winfo.size.height;
	uint8_t* pixels = dd_arena_alloc_uninit(scratch, px_bytes, 16);
	if (pixels == NULL)
	{
		dd_arena_restore(scratch, mark);
		ui_agent_result_fail(ui_agent_call_result(call), iw3_cs("Out of memory capturing screenshot"));
		return;
	}

	dd_image_slice cap = {.pixels = pixels,
	                      .stride = (ptrdiff_t)stride,
	                      .width = winfo.size.width,
	                      .height = winfo.size.height,
	                      .format = DD_PIXEL_BGRA8};
	const dd_status cap_st = pf_window_screenshot(win_key, cap);
	if (cap_st != DD_OK)
	{
		dd_arena_restore(scratch, mark);
		ui_agent_result_fail(ui_agent_call_result(call),
		                     cap_st == DD_INVALID_ARGUMENT
		                         ? iw3_cs("The window has drawn no frame yet: wait_until_idle first")
		                         : iw3_cs("Screenshot capture failed"));
		return;
	}

	dd_image_view view = {.pixels = cap.pixels,
	                      .stride = cap.stride,
	                      .width = cap.width,
	                      .height = cap.height,
	                      .format = cap.format};

	if (has_max && (view.width > (int32_t)max_size_d || view.height > (int32_t)max_size_d))
	{
		const int32_t max_dim = (int32_t)max_size_d;
		int32_t nw = view.width;
		int32_t nh = view.height;
		if (nw >= nh)
		{
			nh = (int32_t)((int64_t)nh * max_dim / nw);
			nw = max_dim;
		}
		else
		{
			nw = (int32_t)((int64_t)nw * max_dim / nh);
			nh = max_dim;
		}
		if (nw < 1)
		{
			nw = 1;
		}
		if (nh < 1)
		{
			nh = 1;
		}
		const size_t rstride = (size_t)nw * 4u;
		uint8_t* rpx = dd_arena_alloc_uninit(scratch, rstride * (size_t)nh, 16);
		if (rpx != NULL)
		{
			dd_image_slice dst = {.pixels = rpx,
			                      .stride = (ptrdiff_t)rstride,
			                      .width = nw,
			                      .height = nh,
			                      .format = DD_PIXEL_BGRA8};
			if (draw_surface_bilinear_resize(view, scratch, dst) == DD_OK)
			{
				view = (dd_image_view){.pixels = dst.pixels,
				                       .stride = dst.stride,
				                       .width = dst.width,
				                       .height = dst.height,
				                       .format = dst.format};
			}
		}
	}

	iw3_image* surf = iw3_image_copy(view);
	if (surf == NULL)
	{
		dd_arena_restore(scratch, mark);
		ui_agent_result_fail(ui_agent_call_result(call), iw3_cs("Out of memory encoding screenshot"));
		return;
	}
	const iw3_file_encode_params params = iw3_file_encode_params_default();
	lf_embedded_metadata meta = {0};
	const iw3_encoded_image* encoded = iw3_save_surface(IW3_SAVE_PNG, surf, &meta, &params, NULL);
	iw3_image_release(surf);
	if (encoded == NULL)
	{
		dd_arena_restore(scratch, mark);
		ui_agent_result_fail(ui_agent_call_result(call), iw3_cs("Could not encode PNG screenshot"));
		return;
	}

	const dd_view_u8 bytes = iw3_encoded_image_data(encoded);
	uint8_t* out_copy = dd_arena_alloc_uninit(scratch, bytes.len, 1);
	if (out_copy == NULL)
	{
		iw3_encoded_image_release(encoded);
		dd_arena_restore(scratch, mark);
		ui_agent_result_fail(ui_agent_call_result(call), iw3_cs("Out of memory storing screenshot"));
		return;
	}
	memcpy(out_copy, bytes.p, bytes.len);
	iw3_encoded_image_release(encoded);

	ui_agent_result* r = ui_agent_call_result(call);
	if (path.len != 0)
	{
		sys_file f = {0};
		dd_error ferr = {0};
		const sys_open_mode mode = {.access = SYS_ACCESS_WRITE,
		                            .disposition = SYS_CREATE_ALWAYS,
		                            .share = SYS_SHARE_ALL};
		if (sys_file_open(path, mode, &f, &ferr) != DD_OK)
		{
			dd_arena_restore(scratch, mark);
			ui_agent_result_fail(r, ferr.text[0] != '\0' ? iw3_cs(ferr.text) : iw3_cs("Could not write screenshot"));
			return;
		}
		size_t written = 0;
		const dd_status wst = sys_file_write_at(&f, 0, dd_view_u8_make(out_copy, bytes.len), &written, &ferr);
		sys_file_close(&f);
		if (wst != DD_OK || written != bytes.len)
		{
			dd_arena_restore(scratch, mark);
			ui_agent_result_fail(r, ferr.text[0] != '\0' ? iw3_cs(ferr.text) : iw3_cs("Could not write screenshot"));
			return;
		}
		char msg[IW3_PATH_CAP + 64];
		const int n = snprintf(msg, sizeof msg, "saved %dx%d to %.*s", view.width, view.height, (int)path.len,
		                       (const char*)path.p);
		ui_agent_result_say(r, n > 0 ? dd_string_make((const uint8_t*)msg, (size_t)n) : iw3_cs("saved"));
		txt_json_writer* jw = ui_agent_result_json(r);
		txt_json_writer_object(jw);
		txt_json_writer_member_integer(jw, iw3_cs("width"), (int64_t)view.width);
		txt_json_writer_member_integer(jw, iw3_cs("height"), (int64_t)view.height);
		txt_json_writer_member_text(jw, iw3_cs("path"), path);
		txt_json_writer_end_object(jw);
		dd_arena_restore(scratch, mark);
		return;
	}

	char dims[64];
	const int dn = snprintf(dims, sizeof dims, "%dx%d", view.width, view.height);
	ui_agent_result_say(r, dn > 0 ? dd_string_make((const uint8_t*)dims, (size_t)dn) : iw3_cs("screenshot"));
	r->image = dd_view_u8_make(out_copy, bytes.len);
	r->image_type = iw3_cs("image/png");
}

/* ---- Tool table ---------------------------------------------------------------------------------------------- */

static const ui_agent_tool iw3_ui_tools_table[] = {
	{
		.name = DD_STR("status"),
		.title = DD_STR("Status"),
		.description = DD_STR(
			"What the application is and is doing: its windows, busy work, problems and withheld tools."),
		.input_schema = DD_STR("{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}"),
		.tier = UI_AGENT_TIER_READ,
		.flags = UI_AGENT_TOOL_READ_ONLY | UI_AGENT_TOOL_IDEMPOTENT,
		.run = tool_status,
	},
	{
		.name = DD_STR("wait_until_idle"),
		.title = DD_STR("Wait until idle"),
		.description = DD_STR("Waits until the windows have caught up and nothing is busy, or the time runs out."),
		.input_schema = DD_STR(
			"{\"type\":\"object\",\"properties\":{\"timeout_s\":{\"type\":\"number\",\"minimum\":0,\"maximum\":600},"
			"\"timeout_ms\":{\"type\":\"integer\",\"minimum\":0},\"quiet_ms\":{\"type\":\"integer\",\"minimum\":0}},"
			"\"additionalProperties\":false}"),
		.tier = UI_AGENT_TIER_READ,
		.flags = UI_AGENT_TOOL_READ_ONLY,
		.run = tool_wait_until_idle,
	},
	{
		.name = DD_STR("ui_state"),
		.title = DD_STR("Read window state"),
		.description = DD_STR("Reads the window's folder, view, items, selection, display, task, dialogs and menu."),
		.input_schema = DD_STR("{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}"),
		.tier = UI_AGENT_TIER_READ,
		.flags = UI_AGENT_TOOL_READ_ONLY | UI_AGENT_TOOL_IDEMPOTENT | UI_AGENT_TOOL_NEEDS_WINDOW,
		.run = tool_ui_state,
	},
	{
		.name = DD_STR("command_list"),
		.title = DD_STR("List commands"),
		.description = DD_STR("Lists the application's commands, their states and their permission tiers."),
		.input_schema = DD_STR("{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}"),
		.tier = UI_AGENT_TIER_READ,
		.flags = UI_AGENT_TOOL_READ_ONLY | UI_AGENT_TOOL_IDEMPOTENT | UI_AGENT_TOOL_NEEDS_WINDOW,
		.run = tool_command_list,
	},
	{
		.name = DD_STR("command_run"),
		.title = DD_STR("Run a command"),
		.description = DD_STR("Runs one of ImageWalker's commands by name."),
		.input_schema = DD_STR(
			"{\"type\":\"object\",\"properties\":{\"command\":{\"type\":\"string\",\"minLength\":1},"
			"\"item\":{\"type\":\"integer\"},"
			"\"wait_s\":{\"type\":\"number\",\"minimum\":0,\"maximum\":600,\"description\":\"How long to wait for the "
			"answer before replying with a job to wait on; 50 by default.\"}"
			"},\"required\":[\"command\"],"
			"\"additionalProperties\":false}"),
		.tier = UI_AGENT_TIER_READ,
		.flags = UI_AGENT_TOOL_NEEDS_WINDOW,
		.run = tool_command_run,
	},
	{
		.name = DD_STR("ui_controls"),
		.title = DD_STR("List controls"),
		.description = DD_STR("Lists the window's controls by their IDs."),
		.input_schema = DD_STR(
			"{\"type\":\"object\",\"properties\":{\"scope\":{\"type\":\"string\"}},\"additionalProperties\":false}"),
		.tier = UI_AGENT_TIER_READ,
		.flags = UI_AGENT_TOOL_READ_ONLY | UI_AGENT_TOOL_IDEMPOTENT | UI_AGENT_TOOL_NEEDS_WINDOW,
		.run = tool_ui_controls,
	},
	{
		.name = DD_STR("ui_act"),
		.title = DD_STR("Act on a control"),
		.description = DD_STR("Activates a control by its ID."),
		.input_schema = DD_STR(
			"{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\",\"minLength\":1},"
			"\"wait_s\":{\"type\":\"number\",\"minimum\":0,\"maximum\":600,\"description\":\"How long to wait for the "
			"answer before replying with a job to wait on; 50 by default.\"}"
			"},\"required\":[\"id\"],\"additionalProperties\":false}"),
		.tier = UI_AGENT_TIER_WRITE,
		.flags = UI_AGENT_TOOL_NEEDS_WINDOW,
		.run = tool_ui_act,
	},
	{
		.name = DD_STR("ui_input"),
		.title = DD_STR("Send input"),
		.description = DD_STR("Sends key chords or text to the window."),
		.input_schema = DD_STR(
			"{\"type\":\"object\",\"properties\":{\"keys\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},"
			"\"text\":{\"type\":\"string\"},\"steps\":{\"type\":\"string\"}},\"additionalProperties\":false}"),
		.tier = UI_AGENT_TIER_WRITE,
		.flags = UI_AGENT_TOOL_NEEDS_WINDOW,
		.run = tool_ui_input,
	},
	{
		.name = DD_STR("dialog_respond"),
		.title = DD_STR("Respond to a dialog"),
		.description = DD_STR("Fills fields, chooses a row, presses a button, or cancels an open dialog."),
		.input_schema = DD_STR(
			"{\"type\":\"object\",\"properties\":{\"cancel\":{\"type\":\"boolean\"},"
			"\"button\":{\"type\":\"string\"},\"choose\":{\"type\":\"string\"},"
			"\"fields\":{\"type\":\"object\"},"
			"\"wait_s\":{\"type\":\"number\",\"minimum\":0,\"maximum\":600,\"description\":\"How long to wait for the "
			"answer before replying with a job to wait on; 50 by default.\"}"
			"},\"additionalProperties\":false}"),
		.tier = UI_AGENT_TIER_READ,
		.flags = UI_AGENT_TOOL_NEEDS_WINDOW,
		.run = tool_dialog_respond,
	},
	{
		.name = DD_STR("menu_respond"),
		.title = DD_STR("Respond to a menu"),
		.description = DD_STR("Chooses a row from an open menu (e.g. 'Settings > Folder tree') or cancels it."),
		.input_schema = DD_STR(
			"{\"type\":\"object\",\"properties\":{\"cancel\":{\"type\":\"boolean\"},"
			"\"choose\":{\"type\":\"string\"},"
			"\"wait_s\":{\"type\":\"number\",\"minimum\":0,\"maximum\":600,\"description\":\"How long to wait for the "
			"answer before replying with a job to wait on; 50 by default.\"}"
			"},\"additionalProperties\":false}"),
		.tier = UI_AGENT_TIER_READ,
		.flags = UI_AGENT_TOOL_NEEDS_WINDOW,
		.run = tool_menu_respond,
	},
	{
		.name = DD_STR("screenshot"),
		.title = DD_STR("Screenshot"),
		.description = DD_STR(
			"A picture of a window as it was last drawn, as PNG, optionally scaled to max_size or saved to path."),
		.input_schema = DD_STR("{\"type\":\"object\",\"properties\":{\"window\":{\"type\":\"integer\"},"
                               "\"path\":{\"type\":\"string\"},\"overwrite\":{\"type\":\"boolean\"},"
                               "\"max_size\":{\"type\":\"integer\",\"minimum\":1}},\"additionalProperties\":false}"),
		.tier = UI_AGENT_TIER_CAPTURE,
		.flags = UI_AGENT_TOOL_READ_ONLY | UI_AGENT_TOOL_NEEDS_WINDOW,
		.run = tool_screenshot,
	},
	{
		.name = DD_STR("navigate"),
		.title = DD_STR("Open a folder or a file"),
		.description = DD_STR(
			"Opens a folder by its full path, as the address box does - or a file's folder, with the file selected "
			"and shown - and answers once the folder has been read, with what the window shows."),
		.input_schema = DD_STR(
			"{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":4096,"
			"\"description\":\"A folder's or a file's full path\"},"
			"\"wait_s\":{\"type\":\"number\",\"minimum\":0,\"maximum\":600,\"description\":\"How long to wait for the "
			"answer before replying with a job to wait on; 50 by default.\"}"
			"},\"required\":[\"path\"],\"additionalProperties\":false}"),
		.tier = UI_AGENT_TIER_READ,
		.flags = UI_AGENT_TOOL_READ_ONLY | UI_AGENT_TOOL_NEEDS_WINDOW,
		.run = tool_navigate,
	},
	{
		.name = DD_STR("select"),
		.title = DD_STR("Select items"),
		.description = DD_STR(
			"Selects items of the folder shown by their file names, in place of the selection, and shows them as a "
			"click does: a photo, the player for a video or a sound, two items compared, or a summary. open opens "
			"the first as a double click does - a folder is browsed; media opens full screen."),
		.input_schema = DD_STR(
			"{\"type\":\"object\",\"properties\":{\"names\":{\"type\":\"array\",\"minItems\":1,\"maxItems\":256,"
			"\"items\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":255}},\"open\":{\"type\":\"boolean\"},"
			"\"wait_s\":{\"type\":\"number\",\"minimum\":0,\"maximum\":600,\"description\":\"How long to wait for the "
			"answer before replying with a job to wait on; 50 by default.\"}"
			"},\"required\":[\"names\"],\"additionalProperties\":false}"),
		.tier = UI_AGENT_TIER_READ,
		.flags = UI_AGENT_TOOL_READ_ONLY | UI_AGENT_TOOL_NEEDS_WINDOW,
		.run = tool_select,
	},
	{
		.name = DD_STR("task_state"),
		.title = DD_STR("Read the task"),
		.description = DD_STR(
			"The task open in the canvas's place - Convert, Rename, Edit: its title and status, whether it is "
			"working, its commands, its panel's controls with their values (which task_set sets), and a page of its "
			"planned review rows (source, destination, state, change, replace, detail)."),
		.input_schema = DD_STR(
			"{\"type\":\"object\",\"properties\":{\"offset\":{\"type\":\"integer\",\"minimum\":0,"
			"\"description\":\"First plan row to return (default 0)\"},\"limit\":{\"type\":\"integer\",\"minimum\":0,"
			"\"maximum\":500,\"description\":\"Maximum plan rows to return (default 100)\"}},"
			"\"additionalProperties\":false}"),
		.tier = UI_AGENT_TIER_READ,
		.flags = UI_AGENT_TOOL_READ_ONLY | UI_AGENT_TOOL_IDEMPOTENT | UI_AGENT_TOOL_NEEDS_WINDOW,
		.run = tool_task_state,
	},
	{
		.name = DD_STR("task_set"),
		.title = DD_STR("Set the task's panel"),
		.description = DD_STR(
			"Sets the control of the task's panel with that label as the user would: true or false for a check box, "
			"a radio button's or a choice's text, a slider's number, a field's text, or press for a button. Answers "
			"with the task once it has settled, or with a dialog the control opened."),
		.input_schema = DD_STR(
			"{\"type\":\"object\",\"properties\":{\"label\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":256},"
			"\"value\":{\"type\":\"string\",\"maxLength\":4096},"
			"\"wait_s\":{\"type\":\"number\",\"minimum\":0,\"maximum\":600,\"description\":\"How long to wait for the "
			"answer before replying with a job to wait on; 50 by default.\"}"
			"},\"required\":[\"label\",\"value\"],\"additionalProperties\":false}"),
		.tier = UI_AGENT_TIER_READ,
		.flags = UI_AGENT_TOOL_NEEDS_WINDOW,
		.run = tool_task_set,
	},
};

const ui_agent_tool* iw3_mcp_ui_tools(size_t* count)
{
	if (count != NULL)
	{
		*count = sizeof iw3_ui_tools_table / sizeof iw3_ui_tools_table[0];
	}
	return iw3_ui_tools_table;
}
