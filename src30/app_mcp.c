// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: What ImageWalker 3.0 tells libdesktop's agent host of itself (app_mcp.h): its name, version, guidance and
// help topics, its window made when a tool first needs it, what each command needs of the session, what keeps the
// window busy, what status adds, what the window offers and the picture types a screenshot is saved as beside PNG.
// The application guidance and window status come from Agent.cpp.

#include "app_mcp.h"

#include "app.h"
#include "app_commands.h"
#include "app_internal.h"
#include "app_version.h"
#include "files.h"
#include "libdesktop/text/strings.h"
#include "model.h"
#include "ui_view.h"
#include "view_items.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static const char IW3_MCP_INSTRUCTIONS[] =
	"Drives ImageWalker 3.0's window, a photo browser and editor: ui_state reads what it shows, navigate opens "
	"a folder and select selects its items by name, item_info reads EXIF/media metadata and dimensions for a "
	"file or the current selection, command_list and command_run work its commands by name - menu opens the "
	"\"...\" menu - ui_controls and ui_act work its bars, mode bar, folder tree, player and task panel as a "
	"user does, dialog_respond and menu_respond answer what opens, and task_state and task_set read (including "
	"planned before/after rows) and set a task's panel. wait_until_idle waits for folders, pictures, "
	"thumbnails and tasks before a screenshot. Call help for more. Close stdin to end the session.";

static const char IW3_MCP_OVERVIEW[] =
	"ImageWalker 3.0 shows a folder: an icon-only left side bar of navigation and modes - Folders, then Edit, "
	"Convert, Rename and Full screen, and the places and pinned favourite folders beneath them - the folder "
	"tree, and the canvas of the folder's items with what the selection shows as beside them: a photo, the "
	"player for a video or a sound, two items compared or a summary. A task - Convert, Rename, Edit - takes "
	"the canvas's place, its panel beside its review, until Close.\n"
	"- ui_state: the folder, the view, the items and the selection, what it shows as, the player, the status and "
	"the task, and any dialog or menu.\n"
	"- navigate opens a folder, or a file's folder with the file shown; select selects items by name, and open "
	"opens the first as a double click does.\n"
	"- item_info reads dimensions, file size, EXIF/camera, GPS, keywords, colour profile and audio/video "
	"metadata for a path (also works standalone via -tool:item_info) or the first selected item.\n"
	"- command_list and command_run: every command by its name, as the menu, the bars and the keys run it; menu "
	"opens the \"...\" menu, which menu_respond chooses from: Settings > Folder tree.\n"
	"- ui_controls and ui_act: everything the window offers now, by id - title/crumb/<folder> and "
	"title/crumb-menu/<folder> for the breadcrumbs, mode/button/<mode>, tree/folder/<folder>, canvas/... for the "
	"items and the player, task/<kind>/<label> for a task's panel, status/... - worked with a user's input.\n"
	"- task_state and task_set read (including planned review rows) and set a task's panel by its labels; "
	"command_run task_run runs it.\n"
	"- wait_until_idle waits for a folder being read, pictures and thumbnails decoding and a task working; "
	"screenshot shows the window.\n"
	"Copying, cutting, pasting, renaming, deleting, transfers, Undo, running and saving tasks need write; Open "
	"with, Show in file browser and the user guide, which open another program, need launch; Exit is not run.";

static const char IW3_MCP_TIERS_HELP[] =
	"A session reads by default. The client's configuration starts it with -mcp-allow: to allow more, "
	"comma-separated:\n"
	"  write    File operations and clipboard (copy, cut, paste, rename, delete, copy_to_folder, move_to_folder, "
	"rotate_left, rotate_right, undo, task_run, *save*), dialog buttons other than Cancel, ui_act, ui_input\n"
	"  capture  screenshot (window, dialog, or other-screen presentation)\n"
	"  network  check_for_updates\n"
	"  launch   open_with, open_with_menu, show_in_folder, help\n"
	"Refused: exit, close_window (left to a user watching -mcp-ui:visible), new_version.\n"
	"-mcp-ui:offscreen or visible makes the window at once, out of sight or on the desktop. "
	"-profile:<folder> keeps settings apart from the user's.";

static const dd_string iw3_mcp_image_exts[] = {
	DD_STR(".jpg"), DD_STR(".jpeg"), DD_STR(".jpe"), DD_STR(".webp"), DD_STR(".jxl"), DD_STR(".avif"),
};

typedef struct iw3_mcp_state
{
	bool initialized;
	dd_arena scratch;
	bool scratch_ready;
	ui_agent_topic topics[2];
	ui_agent_tool tools[UI_AGENT_MAX_TOOLS];
	size_t tool_count;
	ui_agent_app app_table;
} iw3_mcp_state;

static iw3_mcp_state mcp_state;

/* ---- Shared helpers ------------------------------------------------------------------------------------------ */

dd_arena* iw3_mcp_scratch(void)
{
	if (!mcp_state.scratch_ready)
	{
		dd_arena_init_growable(&mcp_state.scratch, iw3_alloc(), 0);
		mcp_state.scratch_ready = true;
	}
	return &mcp_state.scratch;
}

double iw3_mcp_wait_seconds(const ui_agent_call* call)
{
	double wait_s = 50.0;
	if (ui_agent_arg_number(call, iw3_cs("wait_s"), &wait_s))
	{
		if (wait_s < 0.0)
		{
			return 0.0;
		}
		if (wait_s > 600.0)
		{
			return 600.0;
		}
		return wait_s;
	}
	return 50.0;
}

void iw3_mcp_buf_add_i64(ld_string_buf* b, int64_t value)
{
	char digits[32];
	const int n = snprintf(digits, sizeof digits, "%" PRId64, value);
	if (n > 0)
	{
		ld_string_buf_add(b, dd_string_make((const uint8_t*)digits, (size_t)n));
	}
}

void iw3_mcp_buf_add_u64(ld_string_buf* b, uint64_t value)
{
	char digits[32];
	const int n = snprintf(digits, sizeof digits, "%" PRIu64, value);
	if (n > 0)
	{
		ld_string_buf_add(b, dd_string_make((const uint8_t*)digits, (size_t)n));
	}
}

void iw3_mcp_write_text_if(txt_json_writer* json, dd_string key, dd_string value)
{
	if (value.len != 0)
	{
		txt_json_writer_member_text(json, key, value);
	}
}

static bool snapshot_has_modal(const ui_snapshot* snapshot)
{
	const ui_snapshot_node_list nodes = ui_snapshot_nodes(snapshot);
	for (size_t i = 0; i < nodes.len; ++i)
	{
		if ((nodes.p[i].state & UI_STATE_MODAL) != 0)
		{
			return true;
		}
	}
	return false;
}

bool iw3_mcp_refused_while_modal(ui_agent_call* call)
{
	static const char refusal[] =
		"A dialog or menu is open, and input waits behind it: ui_state shows it, dialog_respond answers a "
		"dialog and menu_respond a menu";
	ui_window* window = iw3_frame_window();
	if (window == NULL)
	{
		return false;
	}
	dd_pack pack = dd_pack_alloc(iw3_alloc());
	const ui_snapshot* snapshot = NULL;
	const dd_status status = ui_window_snapshot(window, &pack, &snapshot);
	if (status != DD_OK)
	{
		ui_agent_result_fail(ui_agent_call_result(call), dd_status_name(status));
		return true;
	}
	const bool modal = snapshot_has_modal(snapshot);
	if (pack.allocated && snapshot != NULL)
	{
		dd_block_free(&snapshot->block, iw3_alloc());
	}
	if (!modal)
	{
		return false;
	}
	ui_agent_result_fail(ui_agent_call_result(call), iw3_cs(refusal));
	return true;
}

/* ---- View name and command tiers ----------------------------------------------------------------------------- */

dd_string iw3_mcp_view_name(void)
{
	const uint32_t kinds = iw3_frame_detail_kinds();
	if (kinds == IW3_ALL_DETAIL_KINDS)
	{
		return iw3_cs("details");
	}
	if (kinds == 0)
	{
		return iw3_cs("thumbnails");
	}
	return iw3_cs("mixed");
}

dd_string iw3_mcp_view_type_name(iw3_view_type v)
{
	switch (v)
	{
	case IW3_VIEW_TYPE_ITEMS: return iw3_cs("items");
	case IW3_VIEW_TYPE_MEDIA: return iw3_cs("media");
	case IW3_VIEW_TYPE_EDIT: return iw3_cs("edit");
	case IW3_VIEW_TYPE_MEDIA_EDIT: return iw3_cs("media_edit");
	case IW3_VIEW_TYPE_RENAME: return iw3_cs("rename");
	case IW3_VIEW_TYPE_CONVERT: return iw3_cs("convert");
	case IW3_VIEW_TYPE_OPTIONS: return iw3_cs("options");
	case IW3_VIEW_TYPE_NONE: break;
	}
	return iw3_cs("none");
}

typedef struct iw3_command_rule_entry
{
	iw3_command id;
	ui_agent_tier need;
	const char* why;
} iw3_command_rule_entry;

static const char IW3_MCP_WHY_CHANGES[] = "changes files or the clipboard";
static const char IW3_MCP_WHY_OPENS[] = "opens another program or a folder on the user's desktop";

static const iw3_command_rule_entry iw3_mcp_command_rules[] = {
	{IW3_CMD_EXIT, UI_AGENT_TIER_REFUSED, "ends the session: close the session's input instead"},
	{IW3_CMD_NEW_VERSION, UI_AGENT_TIER_REFUSED, "installs another version of ImageWalker"},

	{IW3_CMD_CHECK_FOR_UPDATES, UI_AGENT_TIER_NETWORK, "asks imagewalker.com for a newer version"},

	{IW3_CMD_OPEN_WITH, UI_AGENT_TIER_LAUNCH, IW3_MCP_WHY_OPENS},
	{IW3_CMD_OPEN_WITH_MENU, UI_AGENT_TIER_LAUNCH, IW3_MCP_WHY_OPENS},
	{IW3_CMD_SHOW_IN_FOLDER, UI_AGENT_TIER_LAUNCH, IW3_MCP_WHY_OPENS},
	{IW3_CMD_HELP, UI_AGENT_TIER_LAUNCH, IW3_MCP_WHY_OPENS},

	{IW3_CMD_COPY, UI_AGENT_TIER_WRITE, IW3_MCP_WHY_CHANGES},
	{IW3_CMD_CUT, UI_AGENT_TIER_WRITE, IW3_MCP_WHY_CHANGES},
	{IW3_CMD_PASTE, UI_AGENT_TIER_WRITE, IW3_MCP_WHY_CHANGES},
	{IW3_CMD_RENAME, UI_AGENT_TIER_WRITE, IW3_MCP_WHY_CHANGES},
	{IW3_CMD_DELETE, UI_AGENT_TIER_WRITE, IW3_MCP_WHY_CHANGES},
	{IW3_CMD_COPY_TO_FOLDER, UI_AGENT_TIER_WRITE, IW3_MCP_WHY_CHANGES},
	{IW3_CMD_MOVE_TO_FOLDER, UI_AGENT_TIER_WRITE, IW3_MCP_WHY_CHANGES},
	{IW3_CMD_UNDO, UI_AGENT_TIER_WRITE, IW3_MCP_WHY_CHANGES},
	{IW3_CMD_TASK_RUN, UI_AGENT_TIER_WRITE, IW3_MCP_WHY_CHANGES},
	{IW3_CMD_ROTATE_LEFT, UI_AGENT_TIER_WRITE, IW3_MCP_WHY_CHANGES},
	{IW3_CMD_ROTATE_RIGHT, UI_AGENT_TIER_WRITE, IW3_MCP_WHY_CHANGES},
	{IW3_CMD_EDIT_SAVE, UI_AGENT_TIER_WRITE, IW3_MCP_WHY_CHANGES},
	{IW3_CMD_EDIT_SAVE_CLOSE, UI_AGENT_TIER_WRITE, IW3_MCP_WHY_CHANGES},
	{IW3_CMD_EDIT_SAVE_AS, UI_AGENT_TIER_WRITE, IW3_MCP_WHY_CHANGES},
	{IW3_CMD_EDIT_SAVE_NEXT, UI_AGENT_TIER_WRITE, IW3_MCP_WHY_CHANGES},
	{IW3_CMD_EDIT_SAVE_PREVIOUS, UI_AGENT_TIER_WRITE, IW3_MCP_WHY_CHANGES},
};

ui_agent_tier iw3_mcp_command_tier(iw3_command id, dd_string* why)
{
	const size_t n = sizeof iw3_mcp_command_rules / sizeof iw3_mcp_command_rules[0];
	for (size_t i = 0; i < n; ++i)
	{
		if (iw3_mcp_command_rules[i].id == id)
		{
			if (why != NULL)
			{
				*why = iw3_cs(iw3_mcp_command_rules[i].why);
			}
			return iw3_mcp_command_rules[i].need;
		}
	}

	if (why != NULL)
	{
		*why = iw3_string_empty();
	}
	return UI_AGENT_TIER_READ;
}

/* ---- Busy and caught-up checks ------------------------------------------------------------------------------- */

static bool task_reviewing(void)
{
	const iw3_view_ops* ops = iw3_frame_view_ops(iw3_frame_active_view());
	if (ops == NULL || ops->reviewing == NULL)
	{
		return false;
	}
	return ops->reviewing(iw3_view_state_instance());
}

static bool task_busy(void)
{
	const iw3_view_ops* ops = iw3_frame_view_ops(iw3_frame_active_view());
	if (ops == NULL)
	{
		return false;
	}
	if (ops->reviewing != NULL && ops->reviewing(iw3_view_state_instance()))
	{
		return true;
	}
	if (ops->progress != NULL)
	{
		const iw3_view_progress p = ops->progress(iw3_view_state_instance());
		if (p.shown)
		{
			return true;
		}
	}
	return false;
}

bool iw3_mcp_task_busy(void)
{
	return task_busy();
}

bool iw3_mcp_window_caught_up(void)
{
	return !task_reviewing();
}

static void add_busy_reasons(ui_agent_list* list, txt_json_writer* json)
{
	if (!iw3_frame_is_open())
	{
		return;
	}
	const iw3_app_state* app = iw3_app_state_get();
	const char* reasons[8];
	size_t count = 0;

	if (app->scanning)
	{
		reasons[count++] = "reading the folder";
	}
	if (app->file_operation_active)
	{
		reasons[count++] = "completing a file operation";
	}
	if (iw3_view_items_loading())
	{
		reasons[count++] = "decoding the picture shown";
	}
	if (iw3_view_items_thumbnails_loading())
	{
		reasons[count++] = "making thumbnails";
	}
	if (app->information_progress_active)
	{
		reasons[count++] = "reading the items' properties";
	}
	if (iw3_frame_task_active() && task_busy())
	{
		reasons[count++] = "working on the task";
	}

	for (size_t i = 0; i < count; ++i)
	{
		const dd_string s = iw3_cs(reasons[i]);
		if (list != NULL)
		{
			ui_agent_list_add(list, s);
		}
		if (json != NULL)
		{
			txt_json_writer_text(json, s);
		}
	}
}

void iw3_mcp_add_busy_reasons(ui_agent_list* list, txt_json_writer* json)
{
	add_busy_reasons(list, json);
}

/* ---- ui_agent_app hooks -------------------------------------------------------------------------------------- */

static dd_status mcp_make_window(void* ctx, dd_error* error)
{
	(void)ctx;
	if (iw3_frame_is_open())
	{
		return DD_OK;
	}
	return iw3_frame_start_window(true, error);
}

static void mcp_update(void* ctx)
{
	(void)ctx;
	if (iw3_frame_is_open())
	{
		iw3_commands_update_state();
	}
}

static void mcp_busy(void* ctx, ui_agent_list* out)
{
	(void)ctx;
	add_busy_reasons(out, NULL);
}

static bool mcp_caught_up(void* ctx)
{
	(void)ctx;
	return iw3_mcp_window_caught_up();
}

static iw3_folder_item_view collection_visible_items(const iw3_collection_state* c)
{
	return (iw3_folder_item_view){(const iw3_folder_item*)c->visible_items.p, c->visible_items.count};
}

static bool extension_to_save_format(dd_string ext, iw3_image_save_format* out)
{
	if (ext.len > 0 && ext.p[0] == '.')
	{
		ext = dd_string_make(ext.p + 1, ext.len - 1);
	}
	if (iw3_text_ieq(ext, iw3_cs("png")))
	{
		*out = IW3_SAVE_PNG;
		return true;
	}
	if (iw3_text_ieq(ext, iw3_cs("jpg")) || iw3_text_ieq(ext, iw3_cs("jpeg")))
	{
		*out = IW3_SAVE_JPEG;
		return true;
	}
	if (iw3_text_ieq(ext, iw3_cs("webp")))
	{
		*out = IW3_SAVE_WEBP;
		return true;
	}
	if (iw3_text_ieq(ext, iw3_cs("jxl")))
	{
		*out = IW3_SAVE_JXL;
		return true;
	}
	if (iw3_text_ieq(ext, iw3_cs("avif")))
	{
		*out = IW3_SAVE_AVIF;
		return true;
	}
	if (iw3_text_ieq(ext, iw3_cs("bmp")))
	{
		*out = IW3_SAVE_BMP;
		return true;
	}
	if (iw3_text_ieq(ext, iw3_cs("tif")) || iw3_text_ieq(ext, iw3_cs("tiff")))
	{
		*out = IW3_SAVE_TIFF;
		return true;
	}
	return false;
}

static void mcp_status(void* ctx, ui_agent_out* out)
{
	(void)ctx;
	const iw3_app_state* app = iw3_app_state_get();
	txt_json_writer* json = out->json;

	txt_json_writer_member_text(json, iw3_cs("profile"),
	                            app->profile_folder[0] != '\0' ? iw3_cs(app->profile_folder)
	                                                           : iw3_cs("the user's own"));

	if (iw3_frame_is_open())
	{
		txt_json_writer_member_text(json, iw3_cs("folder"), app->folder);
		txt_json_writer_member_text(json, iw3_cs("view"), iw3_mcp_view_name());

		const iw3_folder_item_view visible = collection_visible_items(&app->collection);
		iw3_mcp_buf_add_u64(out->text, (uint64_t)visible.len);
		ld_string_buf_add(out->text, iw3_cs(" items in "));
		ld_string_buf_add(out->text, app->folder);
	}
}

static void mcp_view(void* ctx, ui_agent_out* out, size_t listed)
{
	(void)ctx;
	iw3_mcp_write_view(out, listed);
}

static dd_status mcp_encode(void* ctx, const dd_image_view* image, dd_string extension, dd_arena* arena,
                            dd_view_u8* out)
{
	(void)ctx;
	iw3_image_save_format fmt = IW3_SAVE_PNG;
	if (!extension_to_save_format(extension, &fmt))
	{
		return DD_UNSUPPORTED;
	}
	iw3_image* surface = iw3_image_copy(*image);
	if (surface == NULL)
	{
		return DD_NO_MEMORY;
	}
	const iw3_file_encode_params params = iw3_file_encode_params_default();
	lf_embedded_metadata meta = {0};
	const iw3_encoded_image* encoded = iw3_save_surface(fmt, surface, &meta, &params, NULL);
	iw3_image_release(surface);

	if (encoded == NULL)
	{
		return DD_UNSUPPORTED;
	}
	const dd_view_u8 bytes = iw3_encoded_image_data(encoded);
	uint8_t* copy = dd_arena_alloc_uninit(arena, bytes.len, 1);
	if (copy == NULL)
	{
		iw3_encoded_image_release(encoded);
		return DD_NO_MEMORY;
	}
	if (bytes.len != 0)
	{
		memcpy(copy, bytes.p, bytes.len);
	}
	*out = dd_view_of(copy, bytes.len);
	iw3_encoded_image_release(encoded);
	return DD_OK;
}

/* ---- Initialization of static tables ------------------------------------------------------------------------- */

static void ensure_mcp_init(void)
{
	if (mcp_state.initialized)
	{
		return;
	}
	mcp_state.initialized = true;

	mcp_state.topics[0] = (ui_agent_topic){.name = iw3_cs("overview"), .text = iw3_cs(IW3_MCP_OVERVIEW)};
	mcp_state.topics[1] = (ui_agent_topic){.name = iw3_cs("tiers"), .text = iw3_cs(IW3_MCP_TIERS_HELP)};

	size_t n = 0;
	const ui_agent_tool* groups[2];
	size_t counts[2] = {0};
	groups[0] = iw3_mcp_ui_tools(&counts[0]);
	groups[1] = iw3_mcp_item_tools(&counts[1]);
	for (size_t g = 0; g < 2; ++g)
	{
		for (size_t i = 0; i < counts[g] && n < UI_AGENT_MAX_TOOLS; ++i)
		{
			mcp_state.tools[n++] = groups[g][i];
		}
	}
	mcp_state.tool_count = n;

	mcp_state.app_table = (ui_agent_app){
		.name = iw3_cs("ImageWalker 3.0"),
		.version = iw3_cs("3.0.0"),
		.instructions = iw3_cs(IW3_MCP_INSTRUCTIONS),
		.topics = mcp_state.topics,
		.topic_count = 2,
		.tools = mcp_state.tools,
		.tool_count = mcp_state.tool_count,
		.make_window = mcp_make_window,
		.update = mcp_update,
		.busy = mcp_busy,
		.caught_up = mcp_caught_up,
		.status = mcp_status,
		.view = mcp_view,
		.image_types = iw3_mcp_image_exts,
		.image_type_count = sizeof iw3_mcp_image_exts / sizeof iw3_mcp_image_exts[0],
		.encode = mcp_encode,
	};
}

const ui_agent_tool* iw3_mcp_tools(size_t* count)
{
	ensure_mcp_init();
	if (count != NULL)
	{
		*count = mcp_state.tool_count;
	}
	return mcp_state.tools;
}

const ui_agent_app* iw3_mcp_app(void)
{
	ensure_mcp_init();
	return &mcp_state.app_table;
}
