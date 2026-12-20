// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Implements UI_BREADCRUMB segment splitting, path editing, subfolder chevron menus, and path completions.
// The breadcrumb behavior comes from Breadcrumbs.cpp.

#include "app_breadcrumbs.h"

#include "app_icons.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/text/compare.h"
#include "view_folder_tree.h"

#include <stdio.h>
#include <string.h>

static bool crumb_is_sep(uint8_t ch)
{
	return ch == '/' || ch == '\\';
}

static dd_string crumb_escape_mnemonic(dd_string label, dd_slice_u8 storage)
{
	size_t out_len = 0;
	for (size_t i = 0; i < label.len && out_len + 1 < storage.len; ++i)
	{
		if (label.p[i] == '&')
		{
			if (out_len + 2 >= storage.len)
			{
				break;
			}
			storage.p[out_len++] = '&';
		}
		storage.p[out_len++] = label.p[i];
	}
	if (storage.len > 0)
	{
		storage.p[out_len < storage.len ? out_len : storage.len - 1] = 0;
	}
	return (dd_string){storage.p, out_len};
}

static bool crumb_same_path(dd_string a, dd_string b)
{
	while (a.len > 1 && crumb_is_sep(a.p[a.len - 1]) && !(a.len == 3 && a.p[1] == ':'))
	{
		a.len--;
	}
	while (b.len > 1 && crumb_is_sep(b.p[b.len - 1]) && !(b.len == 3 && b.p[1] == ':'))
	{
		b.len--;
	}
	return a.len == b.len && iw3_text_ieq(a, b);
}

void iw3_breadcrumbs_init(iw3_breadcrumbs_state* s)
{
	if (s == NULL)
	{
		return;
	}
	memset(s, 0, sizeof *s);
}

void iw3_breadcrumbs_set_folder(iw3_breadcrumbs_state* s, ui_view* view, uint32_t id, dd_string path)
{
	if (s == NULL)
	{
		return;
	}
	dd_string interned = iw3_intern(path);
	s->folder = interned;
	s->breadcrumb.count = 0;
	s->breadcrumb.hot = 0;
	s->breadcrumb.arrow = 0;
	s->breadcrumb.open = 0;

	iw3_text_copy(dd_slice_of(s->path_buf, sizeof s->path_buf), interned);

	if (interned.len > 0)
	{
		size_t pos = 0;
		size_t count = 0;

		/* Root segment: Windows drive ("C:\" -> label "C:"), UNC ("\\server\share"), or POSIX ("/"). */
		if (interned.len >= 2 && interned.p[1] == ':')
		{
			size_t root_len = (interned.len >= 3 && crumb_is_sep(interned.p[2])) ? 3 : 2;
			dd_string root_path = {interned.p, root_len};
			dd_string root_label = {interned.p, 2};
			s->part_paths[count] = iw3_intern(root_path);
			s->items[count].key = (uint64_t)(count + 1);
			s->items[count].icon = IW3_ICON_HARD_DRIVE;
			s->items[count].flags = UI_CRUMB_CHILDREN;
			iw3_text_copy(dd_slice_of(s->items[count].text, sizeof s->items[count].text), root_label);
			count++;
			pos = root_len;
		}
		else if (interned.len >= 2 && crumb_is_sep(interned.p[0]) && crumb_is_sep(interned.p[1]))
		{
			size_t p = 2;
			while (p < interned.len && !crumb_is_sep(interned.p[p]))
			{
				p++;
			}
			if (p < interned.len)
			{
				p++;
				while (p < interned.len && !crumb_is_sep(interned.p[p]))
				{
					p++;
				}
			}
			dd_string root_path = {interned.p, p};
			s->part_paths[count] = iw3_intern(root_path);
			s->items[count].key = (uint64_t)(count + 1);
			s->items[count].icon = IW3_ICON_HARD_DRIVE;
			s->items[count].flags = UI_CRUMB_CHILDREN;
			iw3_text_copy(dd_slice_of(s->items[count].text, sizeof s->items[count].text), root_path);
			count++;
			pos = p;
		}
		else if (crumb_is_sep(interned.p[0]))
		{
			dd_string root_path = {interned.p, 1};
			s->part_paths[count] = iw3_intern(root_path);
			s->items[count].key = (uint64_t)(count + 1);
			s->items[count].icon = IW3_ICON_HARD_DRIVE;
			s->items[count].flags = UI_CRUMB_CHILDREN;
			iw3_text_copy(dd_slice_of(s->items[count].text, sizeof s->items[count].text), root_path);
			count++;
			pos = 1;
		}

		while (pos < interned.len && count < IW3_BREADCRUMB_MAX_PARTS)
		{
			while (pos < interned.len && crumb_is_sep(interned.p[pos]))
			{
				pos++;
			}
			if (pos >= interned.len)
			{
				break;
			}
			size_t start = pos;
			while (pos < interned.len && !crumb_is_sep(interned.p[pos]))
			{
				pos++;
			}
			dd_string label = {interned.p + start, pos - start};
			dd_string seg_path = {interned.p, pos};
			s->part_paths[count] = iw3_intern(seg_path);
			s->items[count].key = (uint64_t)(count + 1);
			s->items[count].icon = IW3_ICON_FOLDER;
			s->items[count].flags = UI_CRUMB_CHILDREN;
			iw3_text_copy(dd_slice_of(s->items[count].text, sizeof s->items[count].text), label);
			count++;
		}

		s->breadcrumb.count = (uint32_t)count;
	}

	if (view != NULL && ui_view_shown(view))
	{
		ui_update(view, id);
	}
}

void iw3_breadcrumbs_begin_edit(iw3_breadcrumbs_state* s, ui_view* view, uint32_t id)
{
	if (s == NULL)
	{
		return;
	}
	s->breadcrumb.editing = 1u;
	iw3_text_copy(dd_slice_of(s->path_buf, sizeof s->path_buf), s->folder);
	if (view != NULL && ui_view_shown(view))
	{
		ui_update(view, id);
		(void)ui_focus(view, id);
	}
}

void iw3_breadcrumbs_end_edit(iw3_breadcrumbs_state* s, ui_view* view, uint32_t id)
{
	if (s == NULL)
	{
		return;
	}
	s->breadcrumb.editing = 0u;
	if (view != NULL && ui_view_shown(view))
	{
		ui_update(view, id);
	}
}

dd_string iw3_breadcrumbs_path_for_key(const iw3_breadcrumbs_state* s, uint64_t key)
{
	if (s == NULL || key == 0 || key > (uint64_t)s->breadcrumb.count)
	{
		return (dd_string){NULL, 0};
	}
	return s->part_paths[(size_t)(key - 1)];
}

dd_status iw3_breadcrumbs_fill_menu(const iw3_breadcrumbs_state* s, uint64_t item_key, uint32_t open_command,
                                    ui_reply* reply)
{
	if (s == NULL || reply == NULL)
	{
		return DD_INVALID_ARGUMENT;
	}
	if (item_key == 0 || item_key > (uint64_t)s->breadcrumb.count)
	{
		return DD_NOT_FOUND;
	}

	size_t idx = (size_t)(item_key - 1);
	dd_string folder = s->part_paths[idx];
	dd_string next = (idx + 1 < (size_t)s->breadcrumb.count) ? s->part_paths[idx + 1] : (dd_string){NULL, 0};

	iw3_array children;
	iw3_array_init(&children, sizeof(iw3_folder));
	dd_status st = iw3_list_subfolders(folder, NULL, 0, &children);

	char esc_buf[IW3_NAME_CAP];
	size_t added = 0;

	if (st == DD_OK)
	{
		for (size_t i = 0; i < children.count && added < IW3_BREADCRUMB_MAX_MENU_ROWS; ++i)
		{
			const iw3_folder* child = (const iw3_folder*)iw3_array_at(&children, i);
			dd_string text = crumb_escape_mnemonic(child->label, dd_slice_of(esc_buf, sizeof esc_buf));
			uint32_t flags = 0;
			if (next.len > 0 && crumb_same_path(next, child->path))
			{
				flags |= UI_CHOICE_CHECKED | UI_CHOICE_RADIO;
			}
			ui_choice ch = {.text = text,
			                .item = iw3_hash_string_nocase(child->path),
			                .command = open_command,
			                .icon = IW3_ICON_FOLDER,
			                .flags = flags};
			dd_status rst = ui_reply_choice(reply, &ch);
			if (rst != DD_OK)
			{
				iw3_array_free(&children);
				return rst;
			}
			added++;
		}
	}

	iw3_array_free(&children);

	if (added == 0)
	{
		ui_choice none = {.text = st == DD_OK ? iw3_cs("No folders") : iw3_cs("The folder could not be read"),
		                  .flags = UI_CHOICE_DISABLED};
		return ui_reply_choice(reply, &none);
	}
	return DD_OK;
}

dd_status iw3_breadcrumbs_fill_completions(dd_string text, ui_reply* reply)
{
	if (reply == NULL)
	{
		return DD_INVALID_ARGUMENT;
	}
	if (text.len == 0)
	{
		return DD_OK;
	}

	dd_string parent = sys_path_folder(text);
	dd_string prefix = sys_path_file_name(text);
	if (parent.len == 0)
	{
		return DD_OK;
	}
	if (text.len > 0 && crumb_is_sep(text.p[text.len - 1]))
	{
		parent = text;
		prefix = (dd_string){NULL, 0};
	}

	iw3_array children;
	iw3_array_init(&children, sizeof(iw3_folder));
	if (iw3_list_subfolders(parent, NULL, 0, &children) != DD_OK)
	{
		iw3_array_free(&children);
		return DD_OK;
	}

	for (size_t i = 0; i < children.count; ++i)
	{
		const iw3_folder* child = (const iw3_folder*)iw3_array_at(&children, i);
		if (prefix.len > 0)
		{
			if (child->label.len < prefix.len)
			{
				continue;
			}
			dd_string head = {child->label.p, prefix.len};
			if (!iw3_text_ieq(head, prefix))
			{
				continue;
			}
		}
		ui_choice ch = {.text = child->path,
		                .detail = child->label,
		                .item = (uint64_t)(i + 1),
		                .icon = IW3_ICON_FOLDER};
		dd_status st = ui_reply_choice(reply, &ch);
		if (st != DD_OK)
		{
			iw3_array_free(&children);
			return st;
		}
	}

	iw3_array_free(&children);
	return DD_OK;
}
