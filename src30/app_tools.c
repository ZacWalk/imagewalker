// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Implements the bounded tools-file reader, executable discovery, and launch template expansion (Tools.cpp).

#include "app_tools.h"

#include "app_diagnostics.h"
#include "app_util.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/info.h"
#include "libdesktop/sys/listing.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/text/json.h"
#include "libdesktop/text/utf.h"
#include "libdesktop/text/strings.h"

#include <stdio.h>

enum
{
	IW3_TOOLS_MAX_DOC_BYTES = 256u * 1024u,
	IW3_TOOLS_MAX_SCANNED_ENTRIES = 20000u
};

void iw3_tool_configuration_init(iw3_tool_configuration* c)
{
	LD_CHECK(c != NULL);
	iw3_array_init(&c->folders, sizeof(dd_string));
	iw3_array_init(&c->apps, sizeof(iw3_tool_declaration));
	iw3_array_init(&c->issues, sizeof(dd_string));
	c->valid = false;
}

void iw3_tool_configuration_free(iw3_tool_configuration* c)
{
	if (c == NULL)
	{
		return;
	}
	iw3_array_free(&c->folders);
	iw3_array_free(&c->apps);
	iw3_array_free(&c->issues);
	c->valid = false;
}

void iw3_installed_tool_free(iw3_installed_tool* t)
{
	if (t == NULL)
	{
		return;
	}
	iw3_array_free(&t->extensions);
}

void iw3_installed_tools_free(iw3_array* tools)
{
	if (tools == NULL)
	{
		return;
	}
	for (size_t i = 0; i < tools->count; i++)
	{
		iw3_installed_tool_free((iw3_installed_tool*)iw3_array_at(tools, i));
	}
	iw3_array_free(tools);
}

static dd_string normalize_exe_name(dd_string value, dd_slice_u8 buf)
{
	if (value.len == 0)
	{
		return iw3_string_empty();
	}
	for (size_t i = 0; i < value.len; i++)
	{
		const uint8_t ch = value.p[i];
		if (ch == '\\' || ch == '/' || ch == ':' || ch == '"' || ch == '<' || ch == '>' || ch == '|' || ch == '?' ||
		    ch == '*' || ch == '\r' || ch == '\n' || ch == '\t' || ch == '\0')
		{
			return iw3_string_empty();
		}
	}
	const uint8_t last = value.p[value.len - 1u];
	if (last == '.' || last == ' ')
	{
		return iw3_string_empty();
	}

	if (sys_environment_facts_now().family == SYS_FAMILY_WINDOWS)
	{
		const dd_string ext = sys_path_extension(value);
		if (ext.len == 0)
		{
			char tmp[IW3_NAME_CAP];
			const int n = snprintf(tmp, sizeof tmp, "%.*s.exe", (int)value.len, (const char*)value.p);
			if (n <= 0 || (size_t)n >= sizeof tmp)
			{
				return iw3_string_empty();
			}
			return iw3_text_copy(buf, (dd_string){(const uint8_t*)tmp, (size_t)n});
		}
		if (!iw3_text_ieq(ext, iw3_cs(".exe")))
		{
			return iw3_string_empty();
		}
	}
	return iw3_text_copy(buf, value);
}

bool iw3_tools_declaration_usable(const iw3_tool_declaration* decl)
{
	if (decl == NULL)
	{
		return false;
	}
	uint8_t exe_buf[IW3_NAME_CAP];
	if (normalize_exe_name(decl->exe, dd_slice_of(exe_buf, sizeof exe_buf)).len == 0 || decl->invoke.len == 0)
	{
		return false;
	}
	for (size_t i = 0; i < decl->invoke.len; i++)
	{
		const uint8_t ch = decl->invoke.p[i];
		if (ch == '\r' || ch == '\n' || ch == '\0')
		{
			return false;
		}
	}

	size_t start = 0;
	while (start < decl->invoke.len && (decl->invoke.p[start] == ' ' || decl->invoke.p[start] == '\t'))
	{
		start += 1u;
	}
	if (start >= decl->invoke.len)
	{
		return false;
	}
	const dd_string cmd = {decl->invoke.p + start, decl->invoke.len - start};
	size_t prefix_len = 0;
	if (txt_str_starts(cmd, iw3_cs("{exe-path}")))
	{
		prefix_len = 10u;
	}
	else if (txt_str_starts(cmd, iw3_cs("\"{exe-path}\"")))
	{
		prefix_len = 12u;
	}
	if (prefix_len == 0)
	{
		return false;
	}
	return cmd.len == prefix_len || cmd.p[prefix_len] == ' ' || cmd.p[prefix_len] == '\t';
}

dd_status iw3_tools_split_extensions(dd_string text, iw3_array* out_exts)
{
	LD_CHECK(out_exts != NULL);
	char current[IW3_NAME_CAP];
	size_t cur_len = 0;

	for (size_t i = 0; i <= text.len; i++)
	{
		const bool at_end = (i == text.len);
		const uint8_t ch = at_end ? (uint8_t)' ' : text.p[i];
		if (ch == ',' || ch == ';' || ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n')
		{
			if (cur_len > 0)
			{
				char norm[IW3_NAME_CAP];
				size_t norm_len = 0;
				if (current[0] != '.' && norm_len + 1u < sizeof norm)
				{
					norm[norm_len++] = '.';
				}
				for (size_t j = 0; j < cur_len && norm_len + 1u < sizeof norm; j++)
				{
					const uint8_t c = (uint8_t)current[j];
					norm[norm_len++] = (char)((c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c);
				}
				const dd_string ext = {(const uint8_t*)norm, norm_len};
				bool dup = false;
				for (size_t k = 0; k < out_exts->count; k++)
				{
					const dd_string* existing = (const dd_string*)iw3_array_at(out_exts, k);
					if (dd_string_eq(*existing, ext))
					{
						dup = true;
						break;
					}
				}
				if (!dup)
				{
					const dd_string interned = iw3_intern(ext);
					dd_string* slot = (dd_string*)iw3_array_push(out_exts);
					if (slot == NULL)
					{
						return DD_NO_MEMORY;
					}
					*slot = interned;
				}
				cur_len = 0;
			}
		}
		else if (cur_len + 1u < sizeof current)
		{
			current[cur_len++] = (char)ch;
		}
	}
	return DD_OK;
}

iw3_item_kind iw3_tools_parse_group(dd_string text, bool* has_group)
{
	LD_CHECK(has_group != NULL);
	*has_group = true;
	if (iw3_text_ieq(text, iw3_cs("photo")) || iw3_text_ieq(text, iw3_cs("image")))
	{
		return IW3_ITEM_IMAGE;
	}
	if (iw3_text_ieq(text, iw3_cs("video")))
	{
		return IW3_ITEM_VIDEO;
	}
	if (iw3_text_ieq(text, iw3_cs("audio")))
	{
		return IW3_ITEM_AUDIO;
	}
	if (iw3_text_ieq(text, iw3_cs("document")))
	{
		return IW3_ITEM_DOCUMENT;
	}
	*has_group = false;
	return IW3_ITEM_OTHER;
}

static bool push_interned_issue(iw3_array* issues, dd_string msg)
{
	if (issues == NULL)
	{
		return true;
	}
	const dd_string interned = iw3_intern(msg);
	dd_string* slot = (dd_string*)iw3_array_push(issues);
	if (slot == NULL)
	{
		return false;
	}
	*slot = interned;
	return true;
}

static void parse_app_object(const txt_json* doc, txt_json_node obj, iw3_tool_declaration* decl)
{
	memset(decl, 0, sizeof *decl);
	if (txt_json_kind_of(doc, obj) != TXT_JSON_OBJECT)
	{
		return;
	}

	bool valid_fields = true;
	const size_t n = txt_json_member_count(doc, obj);
	for (size_t i = 0; i < n; i++)
	{
		const dd_string key = txt_json_member_key(doc, obj, i);
		const txt_json_node val = txt_json_member_value(doc, obj, i);
		dd_string* target = NULL;
		if (iw3_text_ieq(key, iw3_cs("exe")))
		{
			target = &decl->exe;
		}
		else if (iw3_text_ieq(key, iw3_cs("invoke")))
		{
			target = &decl->invoke;
		}
		else if (iw3_text_ieq(key, iw3_cs("extensions")))
		{
			target = &decl->extensions;
		}
		else if (iw3_text_ieq(key, iw3_cs("group")))
		{
			target = &decl->group;
		}
		else if (iw3_text_ieq(key, iw3_cs("text")))
		{
			target = &decl->text;
		}

		if (target != NULL)
		{
			if (txt_json_kind_of(doc, val) == TXT_JSON_STRING)
			{
				*target = iw3_intern(txt_json_string(doc, val));
			}
			else
			{
				valid_fields = false;
			}
		}
	}

	if (!valid_fields)
	{
		memset(decl, 0, sizeof *decl);
	}
}

void iw3_tools_parse_configuration(dd_string text, iw3_tool_configuration* out)
{
	LD_CHECK(out != NULL);
	iw3_tool_configuration_free(out);
	iw3_tool_configuration_init(out);

	if (text.len == 0 || text.len > IW3_TOOLS_MAX_DOC_BYTES || !txt_utf8_valid(text))
	{
		return;
	}

	txt_json_reader jr;
	txt_json_reader_init(&jr, text);
	txt_json_token tok;
	for (;;)
	{
		if (txt_json_read(&jr, &tok, NULL) != DD_OK)
		{
			return;
		}
		if (tok.depth > 32u)
		{
			return;
		}
		if (tok.kind == TXT_JSON_TOKEN_END)
		{
			break;
		}
	}

	dd_arena scratch = {0};
	dd_arena_init_growable(&scratch, iw3_alloc(), 16384u);
	dd_pack pack = {0};
	pack.alloc = iw3_alloc();
	const txt_json* doc = NULL;

	if (txt_json_parse(text, &scratch, &pack, &doc, NULL) != DD_OK || doc == NULL)
	{
		dd_arena_free(&scratch);
		return;
	}

	const txt_json_node root = txt_json_root(doc);
	if (txt_json_kind_of(doc, root) == TXT_JSON_OBJECT)
	{
		const size_t root_count = txt_json_member_count(doc, root);
		for (size_t i = 0; i < root_count; i++)
		{
			const dd_string key = txt_json_member_key(doc, root, i);
			if (!iw3_text_ieq(key, iw3_cs("tools")))
			{
				continue;
			}
			const txt_json_node tools_obj = txt_json_member_value(doc, root, i);
			if (txt_json_kind_of(doc, tools_obj) != TXT_JSON_OBJECT)
			{
				break;
			}
			out->valid = true;

			const size_t tc = txt_json_member_count(doc, tools_obj);
			for (size_t j = 0; j < tc; j++)
			{
				const dd_string member = txt_json_member_key(doc, tools_obj, j);
				const txt_json_node mval = txt_json_member_value(doc, tools_obj, j);

				if (iw3_text_ieq(member, iw3_cs("folders")))
				{
					if (txt_json_kind_of(doc, mval) != TXT_JSON_ARRAY)
					{
						out->valid = false;
						break;
					}
					const size_t fc = txt_json_element_count(doc, mval);
					for (size_t k = 0; k < fc; k++)
					{
						const txt_json_node elem = txt_json_element(doc, mval, k);
						if (txt_json_kind_of(doc, elem) == TXT_JSON_STRING)
						{
							const dd_string folder = txt_json_string(doc, elem);
							if (folder.len > 0)
							{
								const dd_string interned = iw3_intern(folder);
								dd_string* slot = (dd_string*)iw3_array_push(&out->folders);
								if (slot != NULL)
								{
									*slot = interned;
								}
							}
						}
					}
				}
				else if (iw3_text_ieq(member, iw3_cs("apps")))
				{
					if (txt_json_kind_of(doc, mval) != TXT_JSON_ARRAY)
					{
						out->valid = false;
						break;
					}
					const size_t ac = txt_json_element_count(doc, mval);
					for (size_t k = 0; k < ac; k++)
					{
						const txt_json_node elem = txt_json_element(doc, mval, k);
						iw3_tool_declaration decl;
						parse_app_object(doc, elem, &decl);
						if (iw3_tools_declaration_usable(&decl))
						{
							iw3_tool_declaration* slot = (iw3_tool_declaration*)iw3_array_push(&out->apps);
							if (slot != NULL)
							{
								*slot = decl;
							}
						}
						else
						{
							char msg[256];
							const int mn = snprintf(
								msg, sizeof msg,
								"Tool entry %zu needs an executable base name and an invoke template beginning with {exe-path}.",
								k + 1u);
							if (mn > 0)
							{
								(void)push_interned_issue(&out->issues, (dd_string){(const uint8_t*)msg, (size_t)mn});
							}
						}
					}
				}
			}
			break;
		}
	}

	if (pack.allocated)
	{
		dd_block_free(&doc->block, iw3_alloc());
	}
	dd_arena_free(&scratch);
}

static bool is_absolute_path(dd_string p)
{
	if (p.len == 0)
	{
		return false;
	}
	if (p.p[0] == '/' || p.p[0] == '\\')
	{
		return true;
	}
	return p.len >= 3u && ((p.p[0] >= 'A' && p.p[0] <= 'Z') || (p.p[0] >= 'a' && p.p[0] <= 'z')) && p.p[1] == ':' &&
	       (p.p[2] == '\\' || p.p[2] == '/');
}

typedef struct iw3_pending_dir
{
	dd_string folder; /* interned */
	size_t depth;
} iw3_pending_dir;

typedef struct iw3_found_exe
{
	dd_string name; /* interned */
	dd_string path; /* interned */
} iw3_found_exe;

dd_status iw3_tools_discover(const iw3_tool_configuration* config, size_t max_depth, iw3_array* out_tools,
                             iw3_array* out_issues, const iw3_cancel* cancel, uint32_t cancel_gen)
{
	LD_CHECK(config != NULL);
	LD_CHECK(out_tools != NULL);

	if (!config->valid || config->apps.count == 0)
	{
		return DD_OK;
	}

	const size_t depth_cap = iw3_min_size(max_depth, 4u);

	iw3_array wanted;
	iw3_array_init(&wanted, sizeof(dd_string));
	for (size_t i = 0; i < config->apps.count; i++)
	{
		const iw3_tool_declaration* decl = (const iw3_tool_declaration*)iw3_array_at(&config->apps, i);
		if (!iw3_tools_declaration_usable(decl))
		{
			continue;
		}
		uint8_t exe_buf[IW3_NAME_CAP];
		const dd_string exe = normalize_exe_name(decl->exe, dd_slice_of(exe_buf, sizeof exe_buf));
		if (exe.len > 0)
		{
			const dd_string interned = iw3_intern(exe);
			dd_string* slot = (dd_string*)iw3_array_push(&wanted);
			if (slot == NULL)
			{
				iw3_array_free(&wanted);
				return DD_NO_MEMORY;
			}
			*slot = interned;
		}
	}

	if (wanted.count == 0)
	{
		iw3_array_free(&wanted);
		return DD_OK;
	}

	iw3_array found;
	iw3_array_init(&found, sizeof(iw3_found_exe));

	iw3_array pending;
	iw3_array_init(&pending, sizeof(iw3_pending_dir));

	dd_arena scratch = {0};
	dd_arena_init_growable(&scratch, iw3_alloc(), 16384u);
	size_t scanned = 0;

	for (size_t r = 0; r < config->folders.count; r++)
	{
		const dd_string root = *(const dd_string*)iw3_array_at(&config->folders, r);
		if (!is_absolute_path(root))
		{
			char msg[IW3_PATH_CAP + 64];
			const int mn = snprintf(msg, sizeof msg, "Tool search folder is not absolute: %.*s", (int)root.len,
			                        (const char*)root.p);
			if (mn > 0)
			{
				(void)push_interned_issue(out_issues, (dd_string){(const uint8_t*)msg, (size_t)mn});
			}
			continue;
		}

		sys_file_info root_info;
		if (sys_path_info(root, &root_info, NULL) != DD_OK || root_info.kind != SYS_KIND_DIRECTORY)
		{
			continue;
		}

		iw3_pending_dir* first = (iw3_pending_dir*)iw3_array_push(&pending);
		if (first == NULL)
		{
			break;
		}
		first->folder = root;
		first->depth = 0;

		while (pending.count > 0 && scanned < IW3_TOOLS_MAX_SCANNED_ENTRIES &&
		       (cancel == NULL || !iw3_cancelled(cancel, cancel_gen)))
		{
			const iw3_pending_dir cur = *(const iw3_pending_dir*)iw3_array_last(&pending);
			iw3_array_remove(&pending, pending.count - 1u);

			dd_pack pack = {0};
			pack.alloc = iw3_alloc();
			const dd_block* listing = NULL;
			if (sys_listing_list(cur.folder, true, &scratch, &pack, &listing, NULL) != DD_OK || listing == NULL)
			{
				continue;
			}

			size_t entry_count = 0;
			const sys_entry* entries = sys_listing_entries(listing, &entry_count);
			for (size_t e = 0; e < entry_count && scanned < IW3_TOOLS_MAX_SCANNED_ENTRIES &&
			                   (cancel == NULL || !iw3_cancelled(cancel, cancel_gen));
			     e++)
			{
				scanned += 1u;
				const sys_entry* ent = &entries[e];
				const dd_string name = sys_listing_name(listing, ent);

				const bool is_dir = (ent->flags & SYS_STATE_DIRECTORY) != 0;
				const bool is_link = (ent->flags & SYS_STATE_LINK) != 0;
				if (is_dir && is_link)
				{
					continue;
				}

				char full_buf[IW3_PATH_CAP];
				const bool has_sep = (cur.folder.p[cur.folder.len - 1u] == '/' ||
				                      cur.folder.p[cur.folder.len - 1u] == '\\');
				const int pn = snprintf(full_buf, sizeof full_buf, "%.*s%s%.*s", (int)cur.folder.len,
				                        (const char*)cur.folder.p, has_sep ? "" : "/", (int)name.len,
				                        (const char*)name.p);
				if (pn <= 0 || (size_t)pn >= sizeof full_buf)
				{
					continue;
				}
				const dd_string full = {(const uint8_t*)full_buf, (size_t)pn};

				if (is_dir)
				{
					if (cur.depth < depth_cap)
					{
						iw3_pending_dir* next = (iw3_pending_dir*)iw3_array_push(&pending);
						if (next != NULL)
						{
							next->folder = iw3_intern(full);
							next->depth = cur.depth + 1u;
						}
					}
					continue;
				}

				bool is_wanted = false;
				for (size_t w = 0; w < wanted.count; w++)
				{
					const dd_string* wn = (const dd_string*)iw3_array_at(&wanted, w);
					if (iw3_text_ieq(*wn, name))
					{
						is_wanted = true;
						break;
					}
				}
				if (!is_wanted)
				{
					continue;
				}

				bool already = false;
				for (size_t f = 0; f < found.count; f++)
				{
					const iw3_found_exe* fe = (const iw3_found_exe*)iw3_array_at(&found, f);
					if (iw3_text_ieq(fe->name, name))
					{
						already = true;
						break;
					}
				}
				if (!already)
				{
					iw3_found_exe* fe = (iw3_found_exe*)iw3_array_push(&found);
					if (fe != NULL)
					{
						fe->name = iw3_intern(name);
						fe->path = iw3_intern(full);
					}
				}
			}

			if (pack.allocated)
			{
				dd_block_free(listing, iw3_alloc());
			}
		}
	}

	dd_arena_free(&scratch);
	iw3_array_free(&pending);
	iw3_array_free(&wanted);

	if (cancel != NULL && iw3_cancelled(cancel, cancel_gen))
	{
		iw3_array_free(&found);
		return DD_CANCELLED;
	}

	for (size_t i = 0; i < config->apps.count; i++)
	{
		const iw3_tool_declaration* decl = (const iw3_tool_declaration*)iw3_array_at(&config->apps, i);
		if (!iw3_tools_declaration_usable(decl))
		{
			continue;
		}
		uint8_t exe_buf[IW3_NAME_CAP];
		const dd_string exe = normalize_exe_name(decl->exe, dd_slice_of(exe_buf, sizeof exe_buf));

		dd_string exe_path = iw3_string_empty();
		for (size_t f = 0; f < found.count; f++)
		{
			const iw3_found_exe* fe = (const iw3_found_exe*)iw3_array_at(&found, f);
			if (iw3_text_ieq(fe->name, exe))
			{
				exe_path = fe->path;
				break;
			}
		}
		if (exe_path.len == 0)
		{
			continue;
		}

		iw3_installed_tool tool;
		memset(&tool, 0, sizeof tool);
		tool.name = decl->text.len > 0 ? decl->text : decl->exe;
		tool.executable = exe_path;
		tool.invoke = decl->invoke;
		iw3_array_init(&tool.extensions, sizeof(dd_string));
		(void)iw3_tools_split_extensions(decl->extensions, &tool.extensions);
		if (decl->group.len > 0)
		{
			tool.group = iw3_tools_parse_group(decl->group, &tool.has_group);
			if (!tool.has_group)
			{
				char msg[IW3_NAME_CAP + 64];
				const int mn = snprintf(msg, sizeof msg, "Unknown media group for %.*s: %.*s", (int)decl->exe.len,
				                        (const char*)decl->exe.p, (int)decl->group.len, (const char*)decl->group.p);
				if (mn > 0)
				{
					(void)push_interned_issue(out_issues, (dd_string){(const uint8_t*)msg, (size_t)mn});
				}
			}
		}

		iw3_installed_tool* slot = (iw3_installed_tool*)iw3_array_push(out_tools);
		if (slot == NULL)
		{
			iw3_installed_tool_free(&tool);
			iw3_array_free(&found);
			return DD_NO_MEMORY;
		}
		*slot = tool;
	}

	iw3_array_free(&found);
	return DD_OK;
}

static dd_status append_unique_tool(iw3_array* out_ptrs, const iw3_installed_tool* tool)
{
	for (size_t i = 0; i < out_ptrs->count; i++)
	{
		const iw3_installed_tool* existing = *(const iw3_installed_tool* const*)iw3_array_at(out_ptrs, i);
		if (iw3_path_equal(existing->executable, tool->executable) && dd_string_eq(existing->invoke, tool->invoke))
		{
			return DD_OK;
		}
	}
	const iw3_installed_tool** slot = (const iw3_installed_tool**)iw3_array_push(out_ptrs);
	if (slot == NULL)
	{
		return DD_NO_MEMORY;
	}
	*slot = tool;
	return DD_OK;
}

dd_status iw3_tools_for_target(const iw3_array* installed, iw3_tool_target target, iw3_array* out_ptrs)
{
	LD_CHECK(installed != NULL);
	LD_CHECK(out_ptrs != NULL);
	if (target.path.len == 0)
	{
		return DD_OK;
	}

	uint8_t ext_buf[64];
	const dd_string ext = iw3_lowercase_extension(target.path, dd_slice_of(ext_buf, sizeof ext_buf));

	for (size_t i = 0; i < installed->count; i++)
	{
		const iw3_installed_tool* tool = (const iw3_installed_tool*)iw3_array_at(installed, i);
		for (size_t e = 0; e < tool->extensions.count; e++)
		{
			const dd_string* te = (const dd_string*)iw3_array_at(&tool->extensions, e);
			if (iw3_text_ieq(*te, ext))
			{
				const dd_status st = append_unique_tool(out_ptrs, tool);
				if (st != DD_OK)
				{
					return st;
				}
				break;
			}
		}
	}

	for (size_t i = 0; i < installed->count; i++)
	{
		const iw3_installed_tool* tool = (const iw3_installed_tool*)iw3_array_at(installed, i);
		if (!tool->has_group || tool->group != target.kind)
		{
			continue;
		}
		const dd_status st = append_unique_tool(out_ptrs, tool);
		if (st != DD_OK)
		{
			return st;
		}
	}
	return DD_OK;
}

dd_status iw3_tools_for_targets(const iw3_array* installed, iw3_tool_target_view targets, iw3_array* out_ptrs)
{
	LD_CHECK(installed != NULL);
	LD_CHECK(out_ptrs != NULL);
	if (targets.len == 0)
	{
		return DD_OK;
	}

	dd_status st = iw3_tools_for_target(installed, targets.p[0], out_ptrs);
	if (st != DD_OK)
	{
		return st;
	}

	iw3_array applicable;
	iw3_array_init(&applicable, sizeof(const iw3_installed_tool*));

	for (size_t i = 1u; i < targets.len; i++)
	{
		iw3_array_clear(&applicable);
		st = iw3_tools_for_target(installed, targets.p[i], &applicable);
		if (st != DD_OK)
		{
			iw3_array_free(&applicable);
			return st;
		}

		for (size_t j = out_ptrs->count; j > 0; j--)
		{
			const iw3_installed_tool* tool = *(const iw3_installed_tool* const*)iw3_array_at(out_ptrs, j - 1u);
			if (!iw3_tools_accepts_multiple_items(tool))
			{
				continue;
			}
			bool found = false;
			for (size_t k = 0; k < applicable.count; k++)
			{
				const iw3_installed_tool* cand = *(const iw3_installed_tool* const*)iw3_array_at(&applicable, k);
				if (iw3_path_equal(cand->executable, tool->executable) && dd_string_eq(cand->invoke, tool->invoke))
				{
					found = true;
					break;
				}
			}
			if (!found)
			{
				iw3_array_remove(out_ptrs, j - 1u);
			}
		}
	}

	iw3_array_free(&applicable);
	return DD_OK;
}

static bool contains_substring(dd_string haystack, dd_string needle)
{
	if (needle.len == 0 || haystack.len < needle.len)
	{
		return false;
	}
	for (size_t i = 0; i <= haystack.len - needle.len; i++)
	{
		if (memcmp(haystack.p + i, needle.p, needle.len) == 0)
		{
			return true;
		}
	}
	return false;
}

bool iw3_tools_accepts_multiple_items(const iw3_installed_tool* tool)
{
	LD_CHECK(tool != NULL);
	return contains_substring(tool->invoke, iw3_cs("{item-paths}"));
}

static dd_string replace_all_placeholder(dd_string text, dd_string placeholder, dd_string value, dd_slice_u8 out)
{
	if (out.len == 0)
	{
		return iw3_string_empty();
	}
	size_t pos = 0;
	size_t i = 0;
	while (i < text.len && pos + 1u < out.len)
	{
		if (i + placeholder.len <= text.len && memcmp(text.p + i, placeholder.p, placeholder.len) == 0)
		{
			const size_t copy_len = iw3_min_size(value.len, out.len - 1u - pos);
			if (copy_len > 0)
			{
				memcpy(out.p + pos, value.p, copy_len);
				pos += copy_len;
			}
			i += placeholder.len;
		}
		else
		{
			out.p[pos++] = text.p[i++];
		}
	}
	out.p[pos] = 0;
	return (dd_string){out.p, pos};
}

dd_status iw3_tools_build_arguments(const iw3_installed_tool* tool, dd_view_string items, iw3_array* out_args)
{
	LD_CHECK(tool != NULL);
	LD_CHECK(out_args != NULL);

	const iw3_tool_declaration check_decl = {sys_path_file_name(tool->executable), tool->invoke, iw3_string_empty(),
	                                         iw3_string_empty(), iw3_string_empty()};
	if (!iw3_tools_declaration_usable(&check_decl) || !is_absolute_path(tool->executable) || items.len == 0)
	{
		return DD_OK;
	}
	for (size_t i = 0; i < items.len; i++)
	{
		if (items.p[i].len == 0)
		{
			return DD_OK;
		}
	}
	if (items.len > 1u && !iw3_tools_accepts_multiple_items(tool))
	{
		return DD_OK;
	}

	iw3_array words;
	iw3_array_init(&words, sizeof(dd_string));
	char word[IW3_PATH_CAP];
	size_t word_len = 0;
	bool in_word = false;
	bool quoted = false;

	for (size_t i = 0; i < tool->invoke.len; i++)
	{
		const uint8_t ch = tool->invoke.p[i];
		if (ch == '"')
		{
			quoted = !quoted;
			in_word = true;
			continue;
		}
		if (!quoted && (ch == ' ' || ch == '\t'))
		{
			if (in_word)
			{
				const dd_string interned = iw3_intern((dd_string){(const uint8_t*)word, word_len});
				dd_string* slot = (dd_string*)iw3_array_push(&words);
				if (slot != NULL)
				{
					*slot = interned;
				}
				word_len = 0;
				in_word = false;
			}
			continue;
		}
		if (word_len + 1u < sizeof word)
		{
			word[word_len++] = (char)ch;
		}
		in_word = true;
	}
	if (in_word)
	{
		const dd_string interned = iw3_intern((dd_string){(const uint8_t*)word, word_len});
		dd_string* slot = (dd_string*)iw3_array_push(&words);
		if (slot != NULL)
		{
			*slot = interned;
		}
	}

	if (words.count > 1u)
	{
		char* bufs = (char*)dd_alloc(iw3_alloc_process(), IW3_PATH_CAP * 3u);
		if (bufs == NULL)
		{
			iw3_array_free(&words);
			return DD_NO_MEMORY;
		}
		char* buf1 = bufs;
		char* buf2 = bufs + IW3_PATH_CAP;
		char* buf3 = bufs + IW3_PATH_CAP * 2u;

		for (size_t i = 1u; i < words.count; i++)
		{
			const dd_string w = *(const dd_string*)iw3_array_at(&words, i);
			const dd_string r1 = replace_all_placeholder(w, iw3_cs("{exe-path}"), tool->executable,
			                                             dd_slice_of(buf1, IW3_PATH_CAP));
			const dd_string r2 = replace_all_placeholder(r1, iw3_cs("{item-path}"), items.p[0],
			                                             dd_slice_of(buf2, IW3_PATH_CAP));

			if (!contains_substring(r2, iw3_cs("{item-paths}")))
			{
				const dd_string interned = iw3_intern(r2);
				dd_string* slot = (dd_string*)iw3_array_push(out_args);
				if (slot == NULL)
				{
					dd_free(iw3_alloc_process(), bufs, IW3_PATH_CAP * 3u);
					iw3_array_free(&words);
					return DD_NO_MEMORY;
				}
				*slot = interned;
				continue;
			}

			for (size_t it = 0; it < items.len; it++)
			{
				const dd_string r3 = replace_all_placeholder(r2, iw3_cs("{item-paths}"), items.p[it],
				                                             dd_slice_of(buf3, IW3_PATH_CAP));
				const dd_string interned = iw3_intern(r3);
				dd_string* slot = (dd_string*)iw3_array_push(out_args);
				if (slot == NULL)
				{
					dd_free(iw3_alloc_process(), bufs, IW3_PATH_CAP * 3u);
					iw3_array_free(&words);
					return DD_NO_MEMORY;
				}
				*slot = interned;
			}
		}
		dd_free(iw3_alloc_process(), bufs, IW3_PATH_CAP * 3u);
	}

	iw3_array_free(&words);
	return DD_OK;
}

void iw3_tool_table_init(iw3_tool_table* table)
{
	LD_CHECK(table != NULL);
	iw3_array_init(&table->installed, sizeof(iw3_installed_tool));
	iw3_array_init(&table->issues, sizeof(dd_string));
	iw3_array_init(&table->missing, sizeof(dd_string));
}

void iw3_tool_table_free(iw3_tool_table* table)
{
	if (table == NULL)
	{
		return;
	}
	iw3_installed_tools_free(&table->installed);
	iw3_array_free(&table->issues);
	iw3_array_free(&table->missing);
}

static void report_table_issue(iw3_tool_table* table, dd_string message, dd_string config_file)
{
	char buf[IW3_PATH_CAP + 256];
	const int n = snprintf(buf, sizeof buf, "%.*s\n%.*s", (int)message.len, (const char*)message.p,
	                       (int)config_file.len, (const char*)config_file.p);
	if (n > 0)
	{
		const dd_string full = {(const uint8_t*)buf, (size_t)n < sizeof buf ? (size_t)n : sizeof buf - 1u};
		(void)push_interned_issue(&table->issues, full);
		iw3_diagnostics_write(full);
	}
}

void iw3_tool_table_load(iw3_tool_table* table, dd_string configuration_file, const iw3_cancel* cancel,
                         uint32_t cancel_gen)
{
	LD_CHECK(table != NULL);
	iw3_tool_table_free(table);
	iw3_tool_table_init(table);

	sys_file_info info;
	const dd_status ist = sys_path_info(configuration_file, &info, NULL);
	if (ist != DD_OK || info.kind != SYS_KIND_FILE)
	{
		report_table_issue(table,
		                   (ist != DD_OK && ist != DD_NOT_FOUND)
		                       ? iw3_cs("Tool configuration could not be inspected.")
		                       : iw3_cs("Tool configuration is missing or is not a regular file."),
		                   configuration_file);
		return;
	}

	if (info.size == 0 || info.size > IW3_TOOLS_MAX_DOC_BYTES)
	{
		report_table_issue(table, iw3_cs("Tool configuration is unreadable, empty or exceeds the 256 KiB limit."),
		                   configuration_file);
		return;
	}

	const dd_allocator* alloc = iw3_alloc();
	uint8_t* raw = (uint8_t*)alloc->alloc(alloc->ctx, (size_t)info.size);
	if (raw == NULL)
	{
		return;
	}

	size_t got = 0;
	const dd_status rst = sys_file_read_all(configuration_file, (dd_slice_u8){raw, (size_t)info.size}, &got, NULL);
	if (rst != DD_OK || got != (size_t)info.size)
	{
		alloc->free(alloc->ctx, raw, (size_t)info.size);
		report_table_issue(table, iw3_cs("Tool configuration could not be opened."), configuration_file);
		return;
	}

	dd_string text = {raw, got};
	if (text.len >= 3u && text.p[0] == 0xEFu && text.p[1] == 0xBBu && text.p[2] == 0xBFu)
	{
		text.p += 3u;
		text.len -= 3u;
	}

	iw3_tool_configuration config;
	iw3_tool_configuration_init(&config);
	iw3_tools_parse_configuration(text, &config);
	alloc->free(alloc->ctx, raw, (size_t)info.size);

	if (!config.valid)
	{
		iw3_tool_configuration_free(&config);
		report_table_issue(
			table,
			iw3_cs("Tool configuration must be valid UTF-8 JSON with a tools object containing folders and apps."),
			configuration_file);
		return;
	}

	(void)iw3_array_copy(&table->issues, &config.issues);
	(void)iw3_tools_discover(&config, 4u, &table->installed, &table->issues, cancel, cancel_gen);

	if (cancel == NULL || !iw3_cancelled(cancel, cancel_gen))
	{
		for (size_t i = 0; i < config.apps.count; i++)
		{
			const iw3_tool_declaration* decl = (const iw3_tool_declaration*)iw3_array_at(&config.apps, i);
			uint8_t exe_buf[IW3_NAME_CAP];
			const dd_string name = normalize_exe_name(decl->exe, dd_slice_of(exe_buf, sizeof exe_buf));
			bool found = false;
			for (size_t j = 0; j < table->installed.count; j++)
			{
				const iw3_installed_tool* t = (const iw3_installed_tool*)iw3_array_at(&table->installed, j);
				if (iw3_text_ieq(sys_path_file_name(t->executable), name))
				{
					found = true;
					break;
				}
			}
			if (!found)
			{
				(void)push_interned_issue(&table->missing, decl->text.len > 0 ? decl->text : decl->exe);
			}
		}

		for (size_t i = 0; i < table->issues.count; i++)
		{
			const dd_string* iss = (const dd_string*)iw3_array_at(&table->issues, i);
			char log_buf[IW3_MESSAGE_CAP];
			const int ln = snprintf(log_buf, sizeof log_buf, "tools: %.*s", (int)iss->len, (const char*)iss->p);
			if (ln > 0)
			{
				iw3_diagnostics_write((dd_string){(const uint8_t*)log_buf, (size_t)ln});
			}
		}
	}

	iw3_tool_configuration_free(&config);
}

dd_string iw3_tool_table_issue_summary(const iw3_tool_table* table, dd_slice_u8 out)
{
	LD_CHECK(table != NULL);
	if (out.len == 0)
	{
		return iw3_string_empty();
	}
	out.p[0] = 0;

	if (table->issues.count == 0)
	{
		(void)iw3_text_copy(out, iw3_cs("No tool configuration problems were detected."));
	}
	else
	{
		(void)iw3_text_copy(out, iw3_cs("Tool configuration needs attention:\n"));
		const size_t shown = iw3_min_size(table->issues.count, 20u);
		for (size_t i = 0; i < shown; i++)
		{
			const dd_string* iss = (const dd_string*)iw3_array_at(&table->issues, i);
			(void)iw3_text_append(out, iw3_cs("\n"));
			(void)iw3_text_append(out, *iss);
			(void)iw3_text_append(out, iw3_cs("\n"));
		}
		if (shown != table->issues.count)
		{
			char more[256];
			const int mn = snprintf(
				more, sizeof more,
				"\nShowing %zu of %zu issues. See the diagnostic log beside the executable for the complete list.",
				shown, table->issues.count);
			if (mn > 0)
			{
				(void)iw3_text_append(out, (dd_string){(const uint8_t*)more, (size_t)mn});
			}
		}
	}

	if (table->installed.count > 0)
	{
		(void)iw3_text_append(out, iw3_cs("\n\nFound:"));
		for (size_t i = 0; i < table->installed.count; i++)
		{
			const iw3_installed_tool* t = (const iw3_installed_tool*)iw3_array_at(&table->installed, i);
			(void)iw3_text_append(out, iw3_cs("\n"));
			(void)iw3_text_append(out, t->name);
			(void)iw3_text_append(out, iw3_cs(": "));
			(void)iw3_text_append(out, t->executable);
		}
	}

	if (table->missing.count > 0)
	{
		(void)iw3_text_append(out, iw3_cs("\n\nNot found on this computer:"));
		for (size_t i = 0; i < table->missing.count; i++)
		{
			const dd_string* m = (const dd_string*)iw3_array_at(&table->missing, i);
			(void)iw3_text_append(out, iw3_cs("\n"));
			(void)iw3_text_append(out, *m);
		}
	}

	return iw3_text_of((dd_view_u8){out.p, out.len});
}
