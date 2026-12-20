// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: ImageWalker 3.0's agent session (-mcp) and single tool call (-tool:), served by libdesktop's agent host
// (libdesktop/ui/agent.h), which owns the session, its switches and tiers, its jobs and waits, and the tools any
// window answers. Declares iw3_mcp_app() for pf_config.agent, command tiers, view-state formatting, and shared
// helpers for app_mcp_*.c. docs/mcp.md owns ImageWalker 3.0's part of the session.

#ifndef IW3_APP_MCP_H
#define IW3_APP_MCP_H

#include "app_command_ids.h"
#include "iw3_base.h"
#include "libdesktop/ui/agent.h"
#include "model.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* Returns ImageWalker 3.0's static ui_agent_app table for pf_config.agent. Valid for the process. Any thread. */
const ui_agent_app* iw3_mcp_app(void);

/* Returns ImageWalker 3.0's own tool table and its count in *count. Valid for the process. Any thread. */
const ui_agent_tool* iw3_mcp_tools(size_t* count);

/* Returns the agent-facing name of the current listing view ("details", "thumbnails", or "mixed").
   Static storage. UI thread. */
dd_string iw3_mcp_view_name(void);

/* Returns the agent-facing name of a view type ("items", "media", ..., "none"). Static storage. Any thread. */
dd_string iw3_mcp_view_type_name(iw3_view_type v);

/* Returns the agent permission tier required to run command id, and optionally a static reason string in *why
   (which may be NULL). Any thread. */
ui_agent_tier iw3_mcp_command_tier(iw3_command id, dd_string* why);

/* Whether the window has caught up with what was done (no pending task review). UI thread. */
bool iw3_mcp_window_caught_up(void);

/* Whether the active task is currently reviewing or showing progress. UI thread. */
bool iw3_mcp_task_busy(void);

/* Adds current busy reasons to list and/or json array. UI thread. */
void iw3_mcp_add_busy_reasons(ui_agent_list* list, txt_json_writer* json);

/* Writes the current folder, view, display, items, selection, media, zoom, playback, other-screen and task state
   into out->json (an open object) and out->text (if non-NULL), naming at most `listed` items and selected items.
   UI thread. */
void iw3_mcp_write_view(ui_agent_out* out, size_t listed);

/* Formats the one-line-plus-items view summary into storage and returns a view of it. UI thread. */
dd_string iw3_mcp_view_text(dd_slice_u8 storage, size_t listed);

/* ---- Shared helpers for app_mcp_*.c -------------------------------------------------------------------------- */

/* Checks whether a modal dialog or menu is currently holding the main window; if so, fails `call` with the standard
   refusal message and returns true. UI thread. */
bool iw3_mcp_refused_while_modal(ui_agent_call* call);

/* Returns the wait_s argument clamped to [0, 600], defaulting to 50.0 when absent. UI thread. */
double iw3_mcp_wait_seconds(const ui_agent_call* call);

/* Shared scratch arena for formatting tool results on the UI thread. UI thread only. */
dd_arena* iw3_mcp_scratch(void);

/* Appends a signed 64-bit integer to b. Any thread. */
void iw3_mcp_buf_add_i64(ld_string_buf* b, int64_t value);

/* Appends an unsigned 64-bit integer to b. Any thread. */
void iw3_mcp_buf_add_u64(ld_string_buf* b, uint64_t value);

/* Writes text into json under key when non-empty. Any thread. */
void iw3_mcp_write_text_if(txt_json_writer* json, dd_string key, dd_string value);

/* Tool tables from each area (called once by iw3_mcp_tools / iw3_mcp_app). */
const ui_agent_tool* iw3_mcp_ui_tools(size_t* count);
const ui_agent_tool* iw3_mcp_item_tools(size_t* count);

#ifdef __cplusplus
}
#endif

#endif
