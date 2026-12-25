// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: The lazily listed folder tree model (FolderTree.cpp) and its UI_LIST (UI_LIST_TREE) view in ImageWalker's left slot.

#include "view_folder_tree.h"

#include "app.h"
#include "app_command_ids.h"
#include "app_commands.h"
#include "app_diagnostics.h"
#include "app_icons.h"
#include "app_internal.h"
#include "iw3_async.h"
#include "libdesktop/sys/known.h"
#include "libdesktop/sys/listing.h"
#include "libdesktop/sys/volume.h"
#include "libdesktop/text/compare.h"
#include "libdesktop/ui/bind.h"
#include "libdesktop/ui/command.h"
#include "libdesktop/ui/controls.h"

#include <stdio.h>
#include <string.h>

enum
{
	ID_FOLDER_TREE = 1
};

static const uint32_t IW3_TREE_NO_NODE = UINT32_MAX;

typedef struct iw3_folder_node
{
	iw3_folder folder;
	uint32_t parent;
	uint32_t first_child;
	uint32_t last_child;
	uint32_t next_sibling;
	uint32_t listing; /* iw3_folder_listing_state */
	uint32_t row;     /* its row in the rows last built, while it is shown */
	bool expanded;
	uint8_t reserved[7];
} iw3_folder_node;

/* ---- Path comparison helpers --------------------------------------------------------------------------------- */

static bool is_sep(uint8_t ch)
{
	return ch == '/' || ch == '\\';
}

static dd_string trim_folder_path(dd_string path)
{
	while (path.len > 1 && is_sep(path.p[path.len - 1]) && !(path.len == 3 && path.p[1] == ':'))
	{
		path.len--;
	}
	return path;
}

static bool same_folder(dd_string left, dd_string right)
{
	dd_string a = trim_folder_path(left);
	dd_string b = trim_folder_path(right);
	if (a.len != b.len)
	{
		return false;
	}
	return iw3_text_ieq(a, b);
}

static bool folder_holds(dd_string folder, dd_string candidate)
{
	if (same_folder(folder, candidate))
	{
		return true;
	}
	dd_string f = trim_folder_path(folder);
	dd_string c = trim_folder_path(candidate);
	if (f.len == 0 || c.len <= f.len)
	{
		return false;
	}
	dd_string prefix = {c.p, f.len};
	if (!iw3_text_ieq(f, prefix))
	{
		return false;
	}
	if (is_sep(f.p[f.len - 1]))
	{
		return true;
	}
	return is_sep(c.p[f.len]);
}

static uint64_t folder_key(dd_string path)
{
	return iw3_hash_string_nocase(trim_folder_path(path));
}

/* ---- Model helpers ------------------------------------------------------------------------------------------- */

static iw3_folder_node* node_at(iw3_folder_tree_model* self, uint32_t index)
{
	if (index == IW3_TREE_NO_NODE || (size_t)index >= self->nodes.count)
	{
		return NULL;
	}
	return (iw3_folder_node*)iw3_array_at(&self->nodes, (size_t)index);
}

static const iw3_folder_node* node_at_const(const iw3_folder_tree_model* self, uint32_t index)
{
	if (index == IW3_TREE_NO_NODE || (size_t)index >= self->nodes.count)
	{
		return NULL;
	}
	return (const iw3_folder_node*)iw3_array_at(&self->nodes, (size_t)index);
}

static bool node_has_subfolders(const iw3_folder_node* node)
{
	return node->listing != IW3_FOLDER_LISTING_LISTED || node->first_child != IW3_TREE_NO_NODE;
}

static bool node_is_open(const iw3_folder_node* node)
{
	return node->expanded && node_has_subfolders(node);
}

static uint32_t add_node(iw3_folder_tree_model* self, iw3_folder folder, uint32_t parent)
{
	iw3_folder_node* n = (iw3_folder_node*)iw3_array_push(&self->nodes);
	if (n == NULL)
	{
		return IW3_TREE_NO_NODE;
	}
	n->folder.path = iw3_intern(folder.path);
	n->folder.label = iw3_intern(folder.label);
	n->folder.drive = folder.drive;
	n->parent = parent;
	n->first_child = IW3_TREE_NO_NODE;
	n->last_child = IW3_TREE_NO_NODE;
	n->next_sibling = IW3_TREE_NO_NODE;
	n->listing = IW3_FOLDER_LISTING_UNKNOWN;
	n->row = UINT32_MAX;
	n->expanded = false;
	return (uint32_t)(self->nodes.count - 1);
}

static void link_child(iw3_folder_tree_model* self, uint32_t parent_idx, uint32_t child_idx)
{
	iw3_folder_node* parent = node_at(self, parent_idx);
	if (parent == NULL || child_idx == IW3_TREE_NO_NODE)
	{
		return;
	}
	if (parent->first_child == IW3_TREE_NO_NODE)
	{
		parent->first_child = child_idx;
		parent->last_child = child_idx;
	}
	else
	{
		iw3_folder_node* prev = node_at(self, parent->last_child);
		if (prev != NULL)
		{
			prev->next_sibling = child_idx;
		}
		parent->last_child = child_idx;
	}
}

/* Adds the row of node_idx at depth, after its parent's. False when memory is refused, with the three arrays still of
   one length. */
static bool model_add_row(iw3_folder_tree_model* self, uint32_t node_idx, uint32_t depth)
{
	iw3_folder_node* node = node_at(self, node_idx);
	if (node == NULL)
	{
		return false;
	}
	const iw3_folder_node* parent = node_at_const(self, node->parent);
	const uint32_t parent_row = parent != NULL ? parent->row : UINT32_MAX;
	const size_t at = self->rows.count;
	iw3_folder_row* row = (iw3_folder_row*)iw3_array_push(&self->rows);
	uint32_t* rn = row != NULL ? (uint32_t*)iw3_array_push(&self->row_nodes) : NULL;
	iw3_folder_tree_record* rec = rn != NULL ? (iw3_folder_tree_record*)iw3_array_push(&self->tree_records) : NULL;
	if (rec == NULL)
	{
		iw3_array_remove_range(&self->rows, at, self->rows.count - at);
		iw3_array_remove_range(&self->row_nodes, at, self->row_nodes.count - at);
		return false;
	}
	node->row = (uint32_t)at;

	const bool has_sub = node_has_subfolders(node);
	const bool open = node_is_open(node);
	row->folder = node->folder;
	row->depth = (int32_t)depth;
	row->expandable = has_sub;
	row->expanded = open;
	row->listing = node->listing == IW3_FOLDER_LISTING_PENDING;

	*rn = node_idx;

	rec->key = folder_key(node->folder.path);
	rec->label = node->folder.label;
	rec->path = node->folder.path;
	rec->icon = node->folder.drive ? (uint32_t)IW3_ICON_HARD_DRIVE
	            : open             ? (uint32_t)IW3_ICON_FOLDER_OPEN
	                               : (uint32_t)IW3_ICON_FOLDER;
	rec->parent_row = parent_row;
	rec->depth = depth;
	rec->node_index = node_idx;
	rec->has_children = has_sub ? 1u : 0u;
	rec->ui_state = 0u;
	if (open)
	{
		rec->ui_state |= UI_ITEM_EXPANDED;
	}
	if (node->listing == IW3_FOLDER_LISTING_LISTED)
	{
		rec->ui_state |= UI_ITEM_LOADED;
	}
	if (node_idx == self->selected_node)
	{
		rec->ui_state |= (uint8_t)(UI_ITEM_SELECTED | UI_ITEM_FOCUSED);
	}
	return true;
}

/* The rows of every open folder, in order: a walk over the links alone, so neither the subfolders of one folder nor the
   depth of the nesting has a limit. Roots are not linked as siblings, so each walk ends back at its root. */
static void model_rebuild(iw3_folder_tree_model* self)
{
	iw3_array_clear(&self->rows);
	iw3_array_clear(&self->row_nodes);
	iw3_array_clear(&self->tree_records);

	for (size_t r = 0; r < self->roots.count; ++r)
	{
		const uint32_t root = *(const uint32_t*)iw3_array_at(&self->roots, r);
		uint32_t current = root;
		uint32_t depth = 0;
		while (current != IW3_TREE_NO_NODE)
		{
			/* Each node is shown once at most, so more rows than nodes means the links loop. */
			if (self->rows.count >= self->nodes.count || !model_add_row(self, current, depth))
			{
				return;
			}
			const iw3_folder_node* n = node_at_const(self, current);
			if (n == NULL)
			{
				return;
			}
			if (node_is_open(n) && n->first_child != IW3_TREE_NO_NODE)
			{
				current = n->first_child;
				depth++;
				continue;
			}
			for (;;)
			{
				if (current == root)
				{
					current = IW3_TREE_NO_NODE;
					break;
				}
				n = node_at_const(self, current);
				if (n == NULL)
				{
					return;
				}
				if (n->next_sibling != IW3_TREE_NO_NODE)
				{
					current = n->next_sibling;
					break;
				}
				if (depth == 0)
				{
					return;
				}
				current = n->parent;
				depth--;
			}
		}
	}
}

static void model_open_node(iw3_folder_tree_model* self, uint32_t node_idx)
{
	iw3_folder_node* node = node_at(self, node_idx);
	if (node == NULL)
	{
		return;
	}
	node->expanded = true;
	if (node->listing != IW3_FOLDER_LISTING_UNKNOWN)
	{
		return;
	}
	node->listing = IW3_FOLDER_LISTING_PENDING;
	if (self->request != NULL && !self->request(self->request_ctx, node->folder.path))
	{
		node = node_at(self, node_idx);
		if (node != NULL)
		{
			node->expanded = false;
			node->listing = IW3_FOLDER_LISTING_UNKNOWN;
		}
	}
}

static uint32_t find_pending_node(const iw3_folder_tree_model* self, dd_string folder)
{
	for (size_t i = 0; i < self->nodes.count; ++i)
	{
		const iw3_folder_node* n = (const iw3_folder_node*)iw3_array_at(&self->nodes, i);
		if (n->listing == IW3_FOLDER_LISTING_PENDING && same_folder(n->folder.path, folder))
		{
			return (uint32_t)i;
		}
	}
	return IW3_TREE_NO_NODE;
}

static void model_continue_reveal(iw3_folder_tree_model* self)
{
	if (self->reveal_path.len == 0 || self->roots.count == 0)
	{
		return;
	}

	dd_string target = self->reveal_path;
	uint32_t current = IW3_TREE_NO_NODE;

	for (size_t r = 0; r < self->roots.count; ++r)
	{
		uint32_t idx = *(const uint32_t*)iw3_array_at(&self->roots, r);
		const iw3_folder_node* n = node_at_const(self, idx);
		if (n != NULL && folder_holds(n->folder.path, target))
		{
			current = idx;
			break;
		}
	}

	while (current != IW3_TREE_NO_NODE)
	{
		iw3_folder_node* node = node_at(self, current);
		if (node == NULL)
		{
			break;
		}
		if (same_folder(node->folder.path, target))
		{
			self->reveal_path = (dd_string){NULL, 0};
			self->selected_node = current;
			model_rebuild(self);
			return;
		}
		if (node->listing != IW3_FOLDER_LISTING_LISTED)
		{
			model_open_node(self, current);
			node = node_at(self, current);
			if (node == NULL || node->listing == IW3_FOLDER_LISTING_UNKNOWN)
			{
				/* The listing could not be asked for, so no answer will continue the reveal. */
				break;
			}
			model_rebuild(self);
			return;
		}
		node->expanded = true;

		uint32_t next = IW3_TREE_NO_NODE;
		uint32_t c = node->first_child;
		while (c != IW3_TREE_NO_NODE)
		{
			const iw3_folder_node* cn = node_at_const(self, c);
			if (cn != NULL && folder_holds(cn->folder.path, target))
			{
				next = c;
				break;
			}
			c = cn != NULL ? cn->next_sibling : IW3_TREE_NO_NODE;
		}
		current = next;
	}

	self->reveal_path = (dd_string){NULL, 0};
	self->selected_node = IW3_TREE_NO_NODE;
	model_rebuild(self);
}

/* ---- Model public API ---------------------------------------------------------------------------------------- */

void iw3_folder_tree_model_init(iw3_folder_tree_model* self, iw3_folder_list_request_fn* request, void* ctx)
{
	if (self == NULL)
	{
		return;
	}
	memset(self, 0, sizeof *self);
	self->request = request;
	self->request_ctx = ctx;
	self->selected_node = IW3_TREE_NO_NODE;
	iw3_array_init(&self->nodes, sizeof(iw3_folder_node));
	iw3_array_init(&self->roots, sizeof(uint32_t));
	iw3_array_init(&self->rows, sizeof(iw3_folder_row));
	iw3_array_init(&self->row_nodes, sizeof(uint32_t));
	iw3_array_init(&self->tree_records, sizeof(iw3_folder_tree_record));
}

void iw3_folder_tree_model_free(iw3_folder_tree_model* self)
{
	if (self == NULL)
	{
		return;
	}
	iw3_array_free(&self->nodes);
	iw3_array_free(&self->roots);
	iw3_array_free(&self->rows);
	iw3_array_free(&self->row_nodes);
	iw3_array_free(&self->tree_records);
	self->selected_node = IW3_TREE_NO_NODE;
	self->reveal_path = (dd_string){NULL, 0};
}

void iw3_folder_tree_model_set_roots(iw3_folder_tree_model* self, iw3_folder_view roots)
{
	if (self == NULL)
	{
		return;
	}
	dd_string target = self->reveal_path;
	if (target.len == 0 && self->selected_node != IW3_TREE_NO_NODE)
	{
		const iw3_folder_node* sel = node_at_const(self, self->selected_node);
		if (sel != NULL)
		{
			target = sel->folder.path;
		}
	}

	self->selected_node = IW3_TREE_NO_NODE;
	self->reveal_path = (dd_string){NULL, 0};
	iw3_array_clear(&self->nodes);
	iw3_array_clear(&self->roots);

	for (size_t i = 0; i < roots.len; ++i)
	{
		uint32_t idx = add_node(self, roots.p[i], IW3_TREE_NO_NODE);
		if (idx != IW3_TREE_NO_NODE)
		{
			uint32_t* slot = (uint32_t*)iw3_array_push(&self->roots);
			if (slot != NULL)
			{
				*slot = idx;
			}
		}
	}

	model_rebuild(self);
	if (target.len > 0)
	{
		iw3_folder_tree_model_reveal(self, target);
	}
}

/* Closes node_idx again with its expander, so the next expand asks again, and stops a reveal through it with nothing
   selected. */
static void model_take_back_listing(iw3_folder_tree_model* self, uint32_t node_idx)
{
	iw3_folder_node* node = node_at(self, node_idx);
	if (node == NULL)
	{
		return;
	}
	node->first_child = IW3_TREE_NO_NODE;
	node->last_child = IW3_TREE_NO_NODE;
	node->expanded = false;
	node->listing = IW3_FOLDER_LISTING_UNKNOWN;
	if (self->reveal_path.len > 0 && folder_holds(node->folder.path, self->reveal_path))
	{
		self->reveal_path = (dd_string){NULL, 0};
		self->selected_node = IW3_TREE_NO_NODE;
	}
	model_rebuild(self);
}

void iw3_folder_tree_model_listed(iw3_folder_tree_model* self, dd_string folder, iw3_folder_view subfolders)
{
	if (self == NULL)
	{
		return;
	}
	uint32_t node_idx = find_pending_node(self, folder);
	if (node_idx == IW3_TREE_NO_NODE)
	{
		return;
	}
	iw3_folder_node* node = node_at(self, node_idx);
	if (node == NULL)
	{
		return;
	}
	node->first_child = IW3_TREE_NO_NODE;
	node->last_child = IW3_TREE_NO_NODE;
	node->listing = IW3_FOLDER_LISTING_LISTED;

	const size_t before = self->nodes.count;
	for (size_t i = 0; i < subfolders.len; ++i)
	{
		uint32_t child_idx = add_node(self, subfolders.p[i], node_idx);
		if (child_idx == IW3_TREE_NO_NODE)
		{
			/* A folder shown with some of its subfolders would look complete, so it shows none and asks again. */
			iw3_array_remove_range(&self->nodes, before, self->nodes.count - before);
			model_take_back_listing(self, node_idx);
			return;
		}
		link_child(self, node_idx, child_idx);
	}

	model_rebuild(self);
	model_continue_reveal(self);
}

void iw3_folder_tree_model_list_failed(iw3_folder_tree_model* self, dd_string folder)
{
	if (self == NULL)
	{
		return;
	}
	const uint32_t node_idx = find_pending_node(self, folder);
	if (node_idx != IW3_TREE_NO_NODE)
	{
		model_take_back_listing(self, node_idx);
	}
}

bool iw3_folder_tree_model_selected_row(const iw3_folder_tree_model* self, size_t* out_row)
{
	if (self == NULL || self->selected_node == IW3_TREE_NO_NODE)
	{
		return false;
	}
	for (size_t i = 0; i < self->row_nodes.count; ++i)
	{
		if (*(const uint32_t*)iw3_array_at(&self->row_nodes, i) == self->selected_node)
		{
			if (out_row != NULL)
			{
				*out_row = i;
			}
			return true;
		}
	}
	return false;
}

dd_string iw3_folder_tree_model_selected_path(const iw3_folder_tree_model* self)
{
	if (self == NULL || self->selected_node == IW3_TREE_NO_NODE)
	{
		return (dd_string){NULL, 0};
	}
	const iw3_folder_node* node = node_at_const(self, self->selected_node);
	return node != NULL ? node->folder.path : (dd_string){NULL, 0};
}

bool iw3_folder_tree_model_select(iw3_folder_tree_model* self, size_t row)
{
	if (self == NULL)
	{
		return false;
	}
	self->reveal_path = (dd_string){NULL, 0};
	if (row >= self->row_nodes.count)
	{
		return false;
	}
	uint32_t target = *(const uint32_t*)iw3_array_at(&self->row_nodes, row);
	if (target == self->selected_node)
	{
		return false;
	}
	self->selected_node = target;
	model_rebuild(self);
	return true;
}

bool iw3_folder_tree_model_expand(iw3_folder_tree_model* self, size_t row)
{
	if (self == NULL)
	{
		return false;
	}
	self->reveal_path = (dd_string){NULL, 0};
	if (row >= self->row_nodes.count)
	{
		return false;
	}
	uint32_t node_idx = *(const uint32_t*)iw3_array_at(&self->row_nodes, row);
	const iw3_folder_node* node = node_at_const(self, node_idx);
	if (node == NULL || node_is_open(node) || !node_has_subfolders(node))
	{
		return false;
	}
	model_open_node(self, node_idx);
	model_rebuild(self);
	return true;
}

bool iw3_folder_tree_model_collapse(iw3_folder_tree_model* self, size_t row)
{
	if (self == NULL)
	{
		return false;
	}
	self->reveal_path = (dd_string){NULL, 0};
	if (row >= self->row_nodes.count)
	{
		return false;
	}
	uint32_t node_idx = *(const uint32_t*)iw3_array_at(&self->row_nodes, row);
	iw3_folder_node* node = node_at(self, node_idx);
	if (node == NULL || !node_is_open(node))
	{
		return false;
	}
	node->expanded = false;

	uint32_t above = self->selected_node;
	while (above != IW3_TREE_NO_NODE)
	{
		if (above == node_idx)
		{
			self->selected_node = node_idx;
			break;
		}
		const iw3_folder_node* an = node_at_const(self, above);
		above = an != NULL ? an->parent : IW3_TREE_NO_NODE;
	}

	model_rebuild(self);
	return true;
}

bool iw3_folder_tree_model_toggle(iw3_folder_tree_model* self, size_t row)
{
	if (self == NULL || row >= self->row_nodes.count)
	{
		return false;
	}
	uint32_t node_idx = *(const uint32_t*)iw3_array_at(&self->row_nodes, row);
	const iw3_folder_node* node = node_at_const(self, node_idx);
	if (node == NULL)
	{
		return false;
	}
	return node_is_open(node) ? iw3_folder_tree_model_collapse(self, row) : iw3_folder_tree_model_expand(self, row);
}

bool iw3_folder_tree_model_move(iw3_folder_tree_model* self, iw3_folder_move move, size_t page)
{
	if (self == NULL)
	{
		return false;
	}
	self->reveal_path = (dd_string){NULL, 0};
	if (self->row_nodes.count == 0)
	{
		return false;
	}

	size_t last = self->row_nodes.count - 1;
	size_t row = 0;
	if (!iw3_folder_tree_model_selected_row(self, &row))
	{
		return iw3_folder_tree_model_select(self, move == IW3_FOLDER_MOVE_END ? last : 0);
	}

	size_t step = page > 1 ? page : 1;
	switch (move)
	{
	case IW3_FOLDER_MOVE_UP: return iw3_folder_tree_model_select(self, row > 0 ? row - 1 : 0);
	case IW3_FOLDER_MOVE_DOWN: return iw3_folder_tree_model_select(self, row + 1 <= last ? row + 1 : last);
	case IW3_FOLDER_MOVE_HOME: return iw3_folder_tree_model_select(self, 0);
	case IW3_FOLDER_MOVE_END: return iw3_folder_tree_model_select(self, last);
	case IW3_FOLDER_MOVE_PAGE_UP: return iw3_folder_tree_model_select(self, row > step ? row - step : 0);
	case IW3_FOLDER_MOVE_PAGE_DOWN: return iw3_folder_tree_model_select(self, row + step <= last ? row + step : last);
	case IW3_FOLDER_MOVE_LEFT:
	{
		uint32_t node_idx = *(const uint32_t*)iw3_array_at(&self->row_nodes, row);
		const iw3_folder_node* node = node_at_const(self, node_idx);
		if (node == NULL)
		{
			return false;
		}
		if (node_is_open(node))
		{
			iw3_folder_tree_model_collapse(self, row);
			return false;
		}
		if (node->parent != IW3_TREE_NO_NODE)
		{
			for (size_t i = 0; i < self->row_nodes.count; ++i)
			{
				if (*(const uint32_t*)iw3_array_at(&self->row_nodes, i) == node->parent)
				{
					return iw3_folder_tree_model_select(self, i);
				}
			}
		}
		return false;
	}
	case IW3_FOLDER_MOVE_RIGHT:
	{
		uint32_t node_idx = *(const uint32_t*)iw3_array_at(&self->row_nodes, row);
		const iw3_folder_node* node = node_at_const(self, node_idx);
		if (node == NULL)
		{
			return false;
		}
		if (!node_is_open(node))
		{
			iw3_folder_tree_model_expand(self, row);
			return false;
		}
		return node->listing == IW3_FOLDER_LISTING_LISTED && iw3_folder_tree_model_select(self, row + 1);
	}
	}
	return false;
}

void iw3_folder_tree_model_reveal(iw3_folder_tree_model* self, dd_string path)
{
	if (self == NULL)
	{
		return;
	}
	self->reveal_path = iw3_intern(path);
	model_continue_reveal(self);
}

bool iw3_folder_tree_model_revealing(const iw3_folder_tree_model* self)
{
	return self != NULL && self->reveal_path.len > 0;
}

/* ---- File system enumeration helpers ------------------------------------------------------------------------- */

static int32_t compare_folders(void* ctx, const void* a, const void* b)
{
	(void)ctx;
	const iw3_folder* fa = (const iw3_folder*)a;
	const iw3_folder* fb = (const iw3_folder*)b;
	return txt_icmp(fa->label, fb->label);
}

/* Appends a drive to out. DD_NO_MEMORY when refused. */
static dd_status push_root(iw3_array* out, dd_string path, dd_string label)
{
	iw3_folder* f = (iw3_folder*)iw3_array_push(out);
	if (f == NULL)
	{
		return DD_NO_MEMORY;
	}
	f->path = iw3_intern(path);
	f->label = iw3_intern(label);
	f->drive = true;
	return f->path.len > 0 && f->label.len > 0 ? DD_OK : DD_NO_MEMORY;
}

dd_status iw3_folder_roots(iw3_array* out)
{
	if (out == NULL || out->stride != sizeof(iw3_folder))
	{
		return DD_INVALID_ARGUMENT;
	}

	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);

	const dd_block* drives_block = NULL;
	dd_pack pack = {.alloc = iw3_alloc()};
	dd_status st = sys_drives_scan(&scratch, &pack, &drives_block, NULL);
	if (st != DD_OK)
	{
		dd_arena_free(&scratch);
		return st;
	}

	size_t drive_count = 0;
	const sys_drive* drives = sys_drives_entries(drives_block, &drive_count);

	bool has_drive_letters = false;
	for (size_t i = 0; i < drive_count; ++i)
	{
		dd_string name = dd_block_string(drives_block, drives[i].name);
		if (name.len >= 2 && name.p[1] == ':')
		{
			has_drive_letters = true;
			break;
		}
	}

	if (!has_drive_letters)
	{
		char home_buf[IW3_PATH_CAP];
		dd_string home = {NULL, 0};
		if (sys_known_folder_path(SYS_KNOWN_HOME, dd_slice_of(home_buf, sizeof home_buf), &home, NULL) == DD_OK &&
		    home.len > 0)
		{
			st = push_root(out, home, iw3_cs("Home"));
		}
	}

	bool has_root = false;
	for (size_t i = 0; st == DD_OK && i < drive_count; ++i)
	{
		dd_string name = dd_block_string(drives_block, drives[i].name);
		dd_string vol_name = dd_block_string(drives_block, drives[i].vol_name);
		if (name.len == 0)
		{
			continue;
		}
		if (dd_string_eq(name, iw3_cs("/")))
		{
			has_root = true;
			continue;
		}
		if (out->count > 0)
		{
			const iw3_folder* first = (const iw3_folder*)iw3_array_at(out, 0);
			if (same_folder(name, first->path))
			{
				continue;
			}
		}

		char label_buf[IW3_LINE_CAP];
		dd_string label = {NULL, 0};
		if (has_drive_letters && name.len >= 2 && name.p[1] == ':')
		{
			dd_string letter = {name.p, 2};
			if (vol_name.len > 0)
			{
				int n = snprintf(label_buf, sizeof label_buf, "%.*s (%.*s)", (int)vol_name.len, (const char*)vol_name.p,
				                 (int)letter.len, (const char*)letter.p);
				if (n > 0)
				{
					size_t len = (size_t)n < sizeof label_buf ? (size_t)n : sizeof label_buf - 1;
					label = (dd_string){(const uint8_t*)label_buf, len};
				}
			}
			else
			{
				label = letter;
			}
		}
		else
		{
			label = vol_name.len > 0 ? vol_name : name;
		}
		st = push_root(out, name, label.len > 0 ? label : name);
	}

	if (st == DD_OK && has_root)
	{
		st = push_root(out, iw3_cs("/"), iw3_cs("File System"));
	}

	dd_block_free(drives_block, iw3_alloc());
	dd_arena_free(&scratch);
	return st;
}

dd_status iw3_list_subfolders(dd_string folder, const iw3_cancel* cancel, uint64_t cancel_gen, iw3_array* out)
{
	if (out == NULL || out->stride != sizeof(iw3_folder))
	{
		return DD_INVALID_ARGUMENT;
	}

	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 0);

	const dd_block* listing = NULL;
	dd_pack pack = {.alloc = iw3_alloc()};
	dd_status st = sys_listing_list(folder, false, &scratch, &pack, &listing, NULL);
	if (st != DD_OK)
	{
		dd_arena_free(&scratch);
		return st;
	}

	size_t count = 0;
	const sys_entry* entries = sys_listing_entries(listing, &count);
	uint8_t path_buf[IW3_PATH_CAP];

	for (size_t i = 0; i < count; ++i)
	{
		if (iw3_async_exiting() || (cancel != NULL && iw3_cancel_current(cancel) != cancel_gen))
		{
			dd_block_free(listing, iw3_alloc());
			dd_arena_free(&scratch);
			return DD_CANCELLED;
		}
		if ((entries[i].flags & SYS_STATE_DIRECTORY) == 0 || (entries[i].flags & SYS_STATE_HIDDEN) != 0)
		{
			continue;
		}
		dd_string name = sys_listing_name(listing, &entries[i]);
		if (name.len == 0)
		{
			continue;
		}

		/* The platform's separator, as the frame's own paths have it, so a reveal matches the folders listed. */
		const dd_string path = iw3_path_combine(folder, name, dd_slice_of(path_buf, sizeof path_buf));
		if (path.len == 0)
		{
			continue;
		}

		iw3_folder* f = (iw3_folder*)iw3_array_push(out);
		if (f == NULL)
		{
			dd_block_free(listing, iw3_alloc());
			dd_arena_free(&scratch);
			return DD_NO_MEMORY;
		}
		f->path = iw3_intern(path);
		f->label = iw3_intern(name);
		f->drive = false;
		if (f->path.len == 0 || f->label.len == 0)
		{
			dd_block_free(listing, iw3_alloc());
			dd_arena_free(&scratch);
			return DD_NO_MEMORY;
		}
	}

	dd_block_free(listing, iw3_alloc());
	dd_arena_free(&scratch);
	return iw3_array_sort(out, compare_folders, NULL);
}

/* ---- View state & UI_LIST (tree) binding --------------------------------------------------------------------- */

typedef struct iw3_folder_tree_view_state
{
	ui_view view;
	ui_list_state tree;
} iw3_folder_tree_view_state;

typedef struct iw3_folder_tree_module_state
{
	iw3_folder_tree_model model;
	iw3_folder_tree_events events;
	bool initialized;
} iw3_folder_tree_module_state;

// clang-format off
static const ui_def folder_tree_def[] = {
	{.kind = UI_LIST, .id = ID_FOLDER_TREE, .style = UI_LIST_TREE, .grow = 1,
	 .state = offsetof(iw3_folder_tree_view_state, tree), .flags = UI_DROP | UI_FOCUSABLE | UI_SCROLL_SPLIT_RAIL}
};

static const ui_field folder_tree_fields[] = {
	{.use = UI_USE_KEY, .type = UI_TYPE_U64, .at = offsetof(iw3_folder_tree_record, key)},
	{.use = UI_USE_TITLE, .type = UI_TYPE_STRING, .at = offsetof(iw3_folder_tree_record, label)},
	{.use = UI_USE_ICON, .type = UI_TYPE_U32, .at = offsetof(iw3_folder_tree_record, icon)},
	{.use = UI_USE_STATE, .type = UI_TYPE_U8, .at = offsetof(iw3_folder_tree_record, ui_state)},
	{.use = UI_USE_PARENT, .type = UI_TYPE_U32, .at = offsetof(iw3_folder_tree_record, parent_row)},
	{.use = UI_USE_DEPTH, .type = UI_TYPE_U32, .at = offsetof(iw3_folder_tree_record, depth)},
	{.use = UI_USE_HAS_CHILDREN, .type = UI_TYPE_BOOL, .at = offsetof(iw3_folder_tree_record, has_children)}
};
// clang-format on

static iw3_folder_tree_view_state tree_view = {
	.view = {.def = folder_tree_def, .count = 1, .size = sizeof tree_view, .name = DD_STR("folder_tree")}};

static iw3_folder_tree_module_state state;

/* Outside state, which a reset clears: a listing still running after a reset reads tree_cancel, and a late answer is
   known by the counters it carries. tree_epoch counts resets, and tree_roots counts the sets of drives the subfolders
   were asked under. Workers read nothing else here. */
static iw3_cancel tree_cancel;
static uint64_t tree_epoch;
static uint64_t tree_roots;

static void tree_bind(void)
{
	if (!ui_view_shown(&tree_view.view))
	{
		return;
	}
	/* Unchecked: refused, libdesktop logs it and the tree shows the rows it last had. */
	(void)ui_bind(&tree_view.view, ID_FOLDER_TREE,
	              (ui_binding){.fields = folder_tree_fields,
	                           .field_count = (uint32_t)(sizeof folder_tree_fields / sizeof folder_tree_fields[0]),
	                           .records = state.model.tree_records.p,
	                           .count = (uint32_t)state.model.tree_records.count,
	                           .stride = sizeof(iw3_folder_tree_record)});
	size_t sel_row = 0;
	if (iw3_folder_tree_model_selected_row(&state.model, &sel_row) && sel_row < state.model.tree_records.count)
	{
		const iw3_folder_tree_record* rec = (const iw3_folder_tree_record*)iw3_array_at(&state.model.tree_records,
		                                                                                sel_row);
		tree_view.tree.items.focus = rec->key;
		ui_reveal(&tree_view.view, ID_FOLDER_TREE, rec->key);
	}
}

static bool find_row_by_key(uint64_t key, size_t* out_row)
{
	for (size_t i = 0; i < state.model.tree_records.count; ++i)
	{
		const iw3_folder_tree_record* rec = (const iw3_folder_tree_record*)iw3_array_at(&state.model.tree_records, i);
		if (rec->key == key)
		{
			if (out_row != NULL)
			{
				*out_row = i;
			}
			return true;
		}
	}
	return false;
}

static void report_selected_if_changed(dd_string before)
{
	dd_string after = iw3_folder_tree_model_selected_path(&state.model);
	if (after.len == 0 || (before.len > 0 && same_folder(before, after)))
	{
		return;
	}
	if (state.events.selected != NULL)
	{
		state.events.selected(state.events.ctx, after);
	}
	else if (!iw3_frame_open_folder(after, true, true, iw3_string_empty()))
	{
		/* The frame stayed where it was, so the tree shows that folder again. */
		iw3_folder_tree_reveal(iw3_frame_folder());
	}
}

/* ---- Async folder & root listing ----------------------------------------------------------------------------- */

typedef struct iw3_folder_request_payload
{
	uint64_t generation; /* tree_epoch for the drives, tree_roots for a folder's subfolders */
	uint64_t cancel_gen;
	dd_string folder;
} iw3_folder_request_payload;

typedef struct iw3_folder_list_payload
{
	iw3_array* folders; /* iw3_folder; NULL: the listing failed, or memory for it was refused */
	uint64_t generation;
	dd_string folder;
} iw3_folder_list_payload;

static void free_folders(iw3_array* folders)
{
	if (folders != NULL)
	{
		iw3_array_free(folders);
		dd_free(iw3_alloc(), folders, sizeof *folders);
	}
}

static iw3_array* new_folders(void)
{
	iw3_array* folders = (iw3_array*)dd_alloc(iw3_alloc(), sizeof *folders);
	if (folders != NULL)
	{
		iw3_array_init(folders, sizeof(iw3_folder));
	}
	return folders;
}

/* Shows new drives: listings asked under the drives before are cancelled, and their answers dropped. */
static void set_drives(iw3_folder_view roots)
{
	tree_roots++;
	/* Before the drives are set: setting them reveals the folder again, and its requests carry the new count. */
	(void)iw3_cancel_begin(&tree_cancel);
	iw3_folder_tree_model_set_roots(&state.model, roots);
	tree_bind();
}

static void discard_folder_list(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_folder_list_payload))
	{
		return;
	}
	iw3_folder_list_payload p;
	memcpy(&p, payload.p, sizeof p);
	free_folders(p.folders);
}

static void ui_apply_roots(dd_view_u8 payload);
static void ui_apply_subfolders(dd_view_u8 payload);
static const iw3_disposable_task apply_roots_task = {ui_apply_roots, discard_folder_list};
static const iw3_disposable_task apply_subfolders_task = {ui_apply_subfolders, discard_folder_list};

static void ui_apply_roots(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_folder_list_payload))
	{
		return;
	}
	iw3_folder_list_payload p;
	memcpy(&p, payload.p, sizeof p);
	if (p.folders != NULL && state.initialized && p.generation == tree_epoch)
	{
		set_drives((iw3_folder_view){(const iw3_folder*)p.folders->p, p.folders->count});
	}
	free_folders(p.folders);
}

static void worker_list_roots(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_folder_request_payload) || iw3_async_exiting())
	{
		return;
	}
	iw3_folder_request_payload req;
	memcpy(&req, payload.p, sizeof req);

	iw3_array* folders = new_folders();
	if (folders == NULL)
	{
		/* Unposted: the tree keeps the drives it shows, and the next refresh asks again. */
		return;
	}
	if (iw3_folder_roots(folders) != DD_OK)
	{
		iw3_diagnostics_write(iw3_cs("The folder tree could not list the drives.\n"));
		free_folders(folders);
		return;
	}
	const iw3_folder_list_payload out = {.folders = folders, .generation = req.generation};
	if (iw3_ui_post_disposable(&apply_roots_task, IW3_PAYLOAD(out)) != DD_OK)
	{
		free_folders(folders);
	}
}

static void ui_apply_subfolders(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_folder_list_payload))
	{
		return;
	}
	iw3_folder_list_payload p;
	memcpy(&p, payload.p, sizeof p);
	if (state.initialized && p.generation == tree_roots)
	{
		if (p.folders != NULL)
		{
			iw3_folder_tree_model_listed(&state.model, p.folder,
			                             (iw3_folder_view){(const iw3_folder*)p.folders->p, p.folders->count});
		}
		else
		{
			iw3_folder_tree_model_list_failed(&state.model, p.folder);
		}
		tree_bind();
	}
	free_folders(p.folders);
}

static void worker_list_subfolders(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_folder_request_payload) || iw3_async_exiting())
	{
		return;
	}
	iw3_folder_request_payload req;
	memcpy(&req, payload.p, sizeof req);
	if (iw3_cancel_current(&tree_cancel) != (uint32_t)req.cancel_gen)
	{
		return;
	}

	iw3_array* folders = new_folders();
	if (folders != NULL)
	{
		const dd_status st = iw3_list_subfolders(req.folder, &tree_cancel, req.cancel_gen, folders);
		if (st == DD_CANCELLED)
		{
			free_folders(folders);
			return;
		}
		if (st != DD_OK)
		{
			char msg[IW3_LINE_CAP];
			int n = snprintf(msg, sizeof msg, "The folder tree could not list %.*s.\n", (int)req.folder.len,
			                 (const char*)req.folder.p);
			if (n > 0)
			{
				size_t len = (size_t)n < sizeof msg ? (size_t)n : sizeof msg - 1;
				iw3_diagnostics_write((dd_string){(const uint8_t*)msg, len});
			}
			free_folders(folders);
			folders = NULL;
		}
	}

	/* Posted even without a listing, so the folder is closed again rather than left listing. */
	const iw3_folder_list_payload out = {.folders = folders, .generation = req.generation, .folder = req.folder};
	if (iw3_ui_post_disposable(&apply_subfolders_task, IW3_PAYLOAD(out)) != DD_OK)
	{
		free_folders(folders);
	}
}

static bool on_model_list_request(void* ctx, dd_string folder)
{
	(void)ctx;
	const iw3_folder_request_payload req = {.generation = tree_roots,
	                                        .cancel_gen = iw3_cancel_current(&tree_cancel),
	                                        .folder = iw3_intern(folder)};
	return req.folder.len > 0 && iw3_async_post(IW3_QUEUE_TREE, worker_list_subfolders, IW3_PAYLOAD(req)) == DD_OK;
}

/* ---- View callback & public API ------------------------------------------------------------------------------ */

static dd_string drop_target_path(uint64_t item_key)
{
	size_t row = 0;
	if (item_key != 0 && find_row_by_key(item_key, &row))
	{
		const iw3_folder_tree_record* rec = (const iw3_folder_tree_record*)iw3_array_at(&state.model.tree_records, row);
		return rec->path;
	}
	return iw3_folder_tree_model_selected_path(&state.model);
}

ui_view* iw3_folder_tree_view(void)
{
	return &tree_view.view;
}

uint32_t iw3_folder_tree_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply)
{
	(void)app;
	if (e == NULL)
	{
		return UI_DEFAULT;
	}

	/* What the tree does not handle - other commands and keys, the context menu's choices and why a command is off -
	   goes to the frame, as the other views send it: the window has no callback of its own to catch it. */
	switch (e->type)
	{
	case UI_EV_OPENED: tree_bind(); return UI_DONE;

	case UI_EV_CLOSED: ui_unbind(&tree_view.view, ID_FOLDER_TREE); return UI_DONE;

	case UI_EV_SELECT:
	{
		size_t row = 0;
		if (find_row_by_key(e->in.selection.focus, &row))
		{
			dd_string before = iw3_folder_tree_model_selected_path(&state.model);
			if (iw3_folder_tree_model_select(&state.model, row))
			{
				tree_bind();
				report_selected_if_changed(before);
			}
		}
		return UI_DONE;
	}

	case UI_EV_EXPAND:
	{
		size_t row = 0;
		if (find_row_by_key(e->item, &row) && iw3_folder_tree_model_expand(&state.model, row))
		{
			tree_bind();
		}
		return UI_DONE;
	}

	case UI_EV_COLLAPSE:
	{
		size_t row = 0;
		if (find_row_by_key(e->item, &row))
		{
			dd_string before = iw3_folder_tree_model_selected_path(&state.model);
			if (iw3_folder_tree_model_collapse(&state.model, row))
			{
				tree_bind();
				report_selected_if_changed(before);
			}
		}
		return UI_DONE;
	}

	case UI_EV_OPEN:
	{
		size_t row = 0;
		if (find_row_by_key(e->item, &row))
		{
			dd_string before = iw3_folder_tree_model_selected_path(&state.model);
			iw3_folder_tree_model_select(&state.model, row);
			iw3_folder_tree_model_toggle(&state.model, row);
			tree_bind();
			report_selected_if_changed(before);
		}
		return UI_DONE;
	}

	case UI_EV_KEY:
	{
		size_t sel_row = 0;
		if (e->in.input.kind != UI_IN_KEY_DOWN || !iw3_folder_tree_model_selected_row(&state.model, &sel_row))
		{
			return iw3_frame_common_event(view, e, reply);
		}
		if (e->in.input.key == UI_KEY_ADD)
		{
			if (iw3_folder_tree_model_expand(&state.model, sel_row))
			{
				tree_bind();
			}
			return UI_DONE;
		}
		if (e->in.input.key == UI_KEY_SUBTRACT)
		{
			dd_string before = iw3_folder_tree_model_selected_path(&state.model);
			if (iw3_folder_tree_model_collapse(&state.model, sel_row))
			{
				tree_bind();
				report_selected_if_changed(before);
			}
			return UI_DONE;
		}
		return iw3_frame_common_event(view, e, reply);
	}

	case UI_Q_DROP:
	case UI_EV_DROP:
	{
		const dd_string target = drop_target_path(e->item);
		uint32_t effect = iw3_frame_drop_effect(&e->in.drop, target);
		if (e->type == UI_EV_DROP && effect != UI_EFFECT_NONE)
		{
			const bool is_move = effect == UI_EFFECT_MOVE;
			if (state.events.dropped != NULL)
			{
				state.events.dropped(state.events.ctx, e->in.drop.paths, target, is_move);
			}
			else if (!iw3_frame_transfer_dropped_files(e->in.drop.paths, target, is_move))
			{
				effect = UI_EFFECT_NONE;
			}
		}
		ui_reply_effect(reply, effect);
		return UI_ANSWERED;
	}

	case UI_EV_CONTEXT:
	{
		static const uint32_t cmds[] = {IW3_CMD_OPEN_FOLDER, IW3_CMD_REFRESH, 0, IW3_CMD_COPY_TO_FOLDER,
		                                IW3_CMD_MOVE_TO_FOLDER};
		iw3_frame_track_menu(&tree_view.view, e->in.point, (iw3_command_list){cmds, sizeof cmds / sizeof cmds[0]});
		return UI_DONE;
	}

	case UI_EV_COMMAND:
		if (e->id == IW3_CMD_REFRESH)
		{
			iw3_folder_tree_refresh();
			return UI_DONE;
		}
		return iw3_frame_common_event(view, e, reply);

	default: return iw3_frame_common_event(view, e, reply);
	}
}

void iw3_folder_tree_init(const iw3_folder_tree_events* events)
{
	iw3_folder_tree_reset();
	if (events != NULL)
	{
		state.events = *events;
	}
	iw3_folder_tree_model_init(&state.model, on_model_list_request, NULL);
	state.initialized = true;
}

void iw3_folder_tree_reset(void)
{
	ui_unbind(&tree_view.view, ID_FOLDER_TREE);
	if (state.initialized)
	{
		iw3_folder_tree_model_free(&state.model);
	}
	/* Answers still on their way, and listings still running, belong to the tree that was. */
	tree_epoch++;
	tree_roots++;
	(void)iw3_cancel_begin(&tree_cancel);
	memset(&state, 0, sizeof state);
	state.model.selected_node = IW3_TREE_NO_NODE;
}

void iw3_folder_tree_reveal(dd_string path)
{
	if (!state.initialized || path.len == 0)
	{
		return;
	}
	iw3_folder_tree_model_reveal(&state.model, path);
	tree_bind();
}

void iw3_folder_tree_refresh(void)
{
	if (!state.initialized)
	{
		return;
	}
	/* The folders it shows stay until the drives arrive, and answers to their listings count until then. */
	const iw3_folder_request_payload req = {.generation = tree_epoch};
	/* Unchecked: refused, the tree keeps the drives it shows and the next refresh asks again. */
	(void)iw3_async_post(IW3_QUEUE_TREE, worker_list_roots, IW3_PAYLOAD(req));
}

bool iw3_folder_tree_has_focus(void)
{
	return ui_view_shown(&tree_view.view) && (tree_view.view.flags & UI_VIEW_FOCUS) != 0 &&
	       tree_view.view.focus == ID_FOLDER_TREE;
}

void iw3_folder_tree_focus(void)
{
	if (ui_view_shown(&tree_view.view))
	{
		(void)ui_focus(&tree_view.view, ID_FOLDER_TREE);
	}
}

const iw3_folder_tree_model* iw3_folder_tree_model_get(void)
{
	return &state.model;
}

void iw3_folder_tree_set_roots_for_tests(iw3_folder_view roots)
{
	if (state.initialized)
	{
		set_drives(roots);
	}
}

void iw3_folder_tree_listed_for_tests(dd_string folder, iw3_folder_view subfolders)
{
	if (!state.initialized)
	{
		return;
	}
	iw3_folder_tree_model_listed(&state.model, folder, subfolders);
	tree_bind();
}

void iw3_folder_tree_set_request_for_tests(iw3_folder_list_request_fn* fn, void* ctx)
{
	state.model.request = fn != NULL ? fn : on_model_list_request;
	state.model.request_ctx = fn != NULL ? ctx : NULL;
}

const ui_list_state* iw3_folder_tree_ui_state_for_tests(void)
{
	return &tree_view.tree;
}
