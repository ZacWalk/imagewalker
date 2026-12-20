// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Declares external tool configuration, discovery, and attachment to file types.

#ifndef IW3_APP_TOOLS_H
#define IW3_APP_TOOLS_H

#include "app_text.h"
#include "iw3_base.h"

#ifdef __cplusplus
extern "C"
{
#endif

typedef struct iw3_installed_tool
{
	dd_string name;       /* interned */
	dd_string executable; /* interned */
	dd_string invoke;     /* interned: template using {exe-path}, {item-path}, {item-paths} */
	iw3_array extensions; /* dd_string (interned), lowercase with leading dot */
	iw3_item_kind group;
	bool has_group;
} iw3_installed_tool;

typedef struct iw3_tool_declaration
{
	dd_string exe;        /* interned */
	dd_string invoke;     /* interned */
	dd_string extensions; /* interned */
	dd_string group;      /* interned */
	dd_string text;       /* interned */
} iw3_tool_declaration;

typedef struct iw3_tool_configuration
{
	iw3_array folders; /* dd_string (interned) */
	iw3_array apps;    /* iw3_tool_declaration */
	iw3_array issues;  /* dd_string (interned) */
	bool valid;
} iw3_tool_configuration;

void iw3_tool_configuration_init(iw3_tool_configuration* c);
void iw3_tool_configuration_free(iw3_tool_configuration* c);

void iw3_installed_tool_free(iw3_installed_tool* t);
void iw3_installed_tools_free(iw3_array* tools);

/* Parses UTF-8 JSON configuration (bounded to 256 KiB). Never fails fatally; malformed documents yield valid=false. */
void iw3_tools_parse_configuration(dd_string text, iw3_tool_configuration* out);

/* Requires an executable base name and an invoke template beginning with {exe-path} or "{exe-path}". */
bool iw3_tools_declaration_usable(const iw3_tool_declaration* decl);

/* Splits comma/semicolon/whitespace-separated extensions into lowercase ".ext" interned dd_strings in out_exts. */
dd_status iw3_tools_split_extensions(dd_string text, iw3_array* out_exts);

/* Parses "photo"/"image", "video", "audio", "document". Sets *has_group. */
iw3_item_kind iw3_tools_parse_group(dd_string text, bool* has_group);

/* Scans configured roots up to max_depth (capped at 4) and populates out_tools (iw3_array of iw3_installed_tool) and
   optional out_issues (iw3_array of dd_string). */
dd_status iw3_tools_discover(const iw3_tool_configuration* config, size_t max_depth, iw3_array* out_tools,
                             iw3_array* out_issues, const iw3_cancel* cancel, uint32_t cancel_gen);

typedef struct iw3_tool_target
{
	dd_string path;
	iw3_item_kind kind;
} iw3_tool_target;

typedef struct iw3_tool_target_view
{
	const iw3_tool_target* p;
	size_t len;
} iw3_tool_target_view;

/* Extension tools first, then group tools, deduplicated. out_ptrs is an initialized iw3_array of const
   iw3_installed_tool*. */
dd_status iw3_tools_for_target(const iw3_array* installed, iw3_tool_target target, iw3_array* out_ptrs);
dd_status iw3_tools_for_targets(const iw3_array* installed, iw3_tool_target_view targets, iw3_array* out_ptrs);

bool iw3_tools_accepts_multiple_items(const iw3_installed_tool* tool);

/* Expands invoke template arguments for items into out_args (initialized iw3_array of dd_string, interned). */
dd_status iw3_tools_build_arguments(const iw3_installed_tool* tool, dd_view_string items, iw3_array* out_args);

typedef struct iw3_tool_table
{
	iw3_array installed; /* iw3_installed_tool */
	iw3_array issues;    /* dd_string (interned) */
	iw3_array missing;   /* dd_string (interned) */
} iw3_tool_table;

void iw3_tool_table_init(iw3_tool_table* table);
void iw3_tool_table_free(iw3_tool_table* table);
void iw3_tool_table_load(iw3_tool_table* table, dd_string configuration_file, const iw3_cancel* cancel,
                         uint32_t cancel_gen);
dd_string iw3_tool_table_issue_summary(const iw3_tool_table* table, dd_slice_u8 out);

#ifdef __cplusplus
}
#endif

#endif
