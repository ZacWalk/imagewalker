// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Dialogs owned by MainWindowFiles.cpp: the Copy/Move folder search dialog, the Open with
// chooser, Rename, Delete confirmation, and the per-item transfer report dialog.

#include "app_dialogs.h"

#include "app.h"
#include "app_internal.h"
#include "app_text.h"
#include "app_theme.h"
#include "app_tools.h"
#include "app_util.h"
#include "files.h"
#include "iw3_async.h"
#include "libdesktop/draw/list.h"
#include "libdesktop/draw/paint.h"
#include "libdesktop/platform/dialogs.h"
#include "libdesktop/platform/window.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/known.h"
#include "libdesktop/sys/launch.h"
#include "libdesktop/sys/listing.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/settings.h"
#include "libdesktop/sys/sync.h"
#include "libdesktop/sys/trash.h"
#include "libdesktop/text/compare.h"
#include "libdesktop/text/fuzzy.h"
#include "libdesktop/text/strings.h"
#include "libdesktop/text/wildcard.h"
#include "libdesktop/ui/bind.h"
#include "libdesktop/ui/controls.h"
#include "libdesktop/ui/event.h"
#include "ui_dialog.h"
#include "view_folder_tree.h"
#include "view_items.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* ---- Shared helpers ------------------------------------------------------------------------------------------ */

enum
{
	IW3_DLG_MAX_PREVIEWS = 6,
	IW3_DLG_MAX_CANDIDATES = 512,
	IW3_DLG_MAX_RANKED = 32,
	IW3_DLG_MAX_OW_ENTRIES = 64,
	IW3_DLG_MAX_REPORT_ROWS = 512
};

static dd_string trim_ascii(dd_string s)
{
	while (s.len > 0 && (s.p[0] == ' ' || s.p[0] == '\t' || s.p[0] == '\r' || s.p[0] == '\n'))
	{
		s.p++;
		s.len--;
	}
	while (s.len > 0 &&
	       (s.p[s.len - 1] == ' ' || s.p[s.len - 1] == '\t' || s.p[s.len - 1] == '\r' || s.p[s.len - 1] == '\n'))
	{
		s.len--;
	}
	return s;
}

static void normalize_folder_buf(dd_string raw, dd_slice_u8 out, dd_string* out_view)
{
	dd_string trimmed = trim_ascii(raw);
	if (trimmed.len == 0)
	{
		if (out.len > 0)
		{
			out.p[0] = 0;
		}
		*out_view = iw3_cs("");
		return;
	}
	dd_string copied = iw3_text_copy(out, trimmed);
	while (copied.len > 1 && (copied.p[copied.len - 1] == '\\' || copied.p[copied.len - 1] == '/') &&
	       !(copied.len == 3 && copied.p[1] == ':'))
	{
		copied.len--;
		out.p[copied.len] = 0;
	}
	*out_view = copied;
}

static bool looks_like_path_str(dd_string text)
{
	const dd_string t = trim_ascii(text);
	if (t.len == 0)
	{
		return false;
	}
	for (size_t i = 0; i < t.len; i++)
	{
		if (t.p[i] == '\\' || t.p[i] == '/')
		{
			return true;
		}
	}
	return t.len >= 2 && t.p[1] == ':';
}

static bool is_absolute_path_str(dd_string path)
{
	if (path.len >= 2 && path.p[1] == ':')
	{
		return true;
	}
	if (path.len >= 1 && (path.p[0] == '/' || path.p[0] == '\\'))
	{
		return true;
	}
	return false;
}

static bool qualified_transfer_folder_str(dd_string path)
{
	if (!is_absolute_path_str(path))
	{
		return false;
	}
	if (path.len >= 2 && path.p[1] == ':' && (path.len < 3 || (path.p[2] != '\\' && path.p[2] != '/')))
	{
		return false; /* A drive-relative path is not a destination. */
	}
	for (size_t i = 0; i < path.len; i++)
	{
		if (path.p[i] == '\0')
		{
			return false;
		}
	}
	size_t i = 0;
	if (path.len >= 2 && path.p[1] == ':')
	{
		i = 2;
		if (i < path.len && (path.p[i] == '\\' || path.p[i] == '/'))
		{
			i++;
		}
	}
	else if (path.len >= 2 && path.p[0] == '\\' && path.p[1] == '\\')
	{
		i = 2;
	}
	else if (path.len >= 1 && (path.p[0] == '/' || path.p[0] == '\\'))
	{
		i = 1;
	}
	while (i < path.len)
	{
		size_t start = i;
		while (i < path.len && path.p[i] != '\\' && path.p[i] != '/')
		{
			i++;
		}
		const dd_string comp = {path.p + start, i - start};
		if (comp.len > 0 && !dd_string_eq(comp, iw3_cs(".")) && !dd_string_eq(comp, iw3_cs("..")))
		{
			if (iw3_validate_file_name(comp) != IW3_NAME_OK)
			{
				return false;
			}
		}
		if (i < path.len)
		{
			i++;
		}
	}
	return true;
}

/* ---- Open With usage tracking -------------------------------------------------------------------------------- */

dd_string iw3_open_with_key(dd_string identity, dd_slice_u8 out)
{
	uint64_t hash = UINT64_C(14695981039346656037);
	for (size_t i = 0; i < identity.len; i++)
	{
		uint8_t c = identity.p[i];
		if (c >= 'A' && c <= 'Z')
		{
			c = (uint8_t)(c + ('a' - 'A'));
		}
		hash ^= (uint64_t)c;
		hash *= UINT64_C(1099511628211);
	}
	const int n = snprintf((char*)out.p, out.len, "entry-%" PRIu64, hash);
	if (n < 0 || (size_t)n >= out.len)
	{
		if (out.len > 0)
		{
			out.p[0] = 0;
		}
		return iw3_cs("");
	}
	return (dd_string){out.p, (size_t)n};
}

int32_t iw3_open_with_uses(dd_string key)
{
	const sys_settings* s = iw3_settings_store();
	if (s == NULL)
	{
		return 0;
	}
	int32_t val = 0;
	if (sys_settings_get_i32(s, iw3_cs("OpenWith"), key, &val))
	{
		return val > 0 ? val : 0;
	}
	return 0;
}

void iw3_open_with_record_use(dd_string key)
{
	sys_settings* s = iw3_settings_store();
	if (s == NULL)
	{
		return;
	}
	const int32_t count = iw3_open_with_uses(key);
	const int32_t next = count == INT32_MAX ? count : count + 1;
	(void)sys_settings_set_i32(s, iw3_cs("OpenWith"), key, next);
}

/* ---- Preview strip helper ------------------------------------------------------------------------------------ */

static void load_preview_thumbnails(dd_view_string paths, const iw3_image* out_imgs[IW3_DLG_MAX_PREVIEWS],
                                    size_t* out_count)
{
	*out_count = 0;
	for (size_t i = 0; i < paths.len && *out_count < IW3_DLG_MAX_PREVIEWS; i++)
	{
		const iw3_image* img = iw3_view_items_cached_thumbnail(paths.p[i]);
		if (img != NULL)
		{
			out_imgs[(*out_count)++] = img;
			continue;
		}
		if (iw3_classify(paths.p[i], false) == IW3_ITEM_IMAGE)
		{
			iw3_image* decoded = iw3_load_thumbnail(paths.p[i], 92, 68);
			if (decoded != NULL)
			{
				out_imgs[(*out_count)++] = decoded;
			}
		}
	}
}

static bool dlg_folder_exists(dd_string path)
{
	sys_path_state st;
	dd_error err;
	return sys_path_state_get(path, &st, &err) == DD_OK && st.presence == SYS_PRESENCE_FOUND &&
	       (st.flags & SYS_STATE_DIRECTORY) != 0;
}

static bool dlg_file_exists(dd_string path)
{
	sys_path_state st;
	dd_error err;
	return sys_path_state_get(path, &st, &err) == DD_OK && st.presence == SYS_PRESENCE_FOUND;
}

static void paint_preview_strip(const ui_paint_event* p, const iw3_preview_strip* strip, size_t total_count)
{
	const float s = p->scale > 0.0f ? p->scale : 1.0f;
	const ui_theme* theme = iw3_theme_current();

	draw_list_fill_rounded_rect(p->rec, p->pixels, (int32_t)(4.0f * s), ui_color_draw(theme->panel));

	const size_t n = strip->count;
	const int32_t gap = (int32_t)(6.0f * s);
	const int32_t pad = (int32_t)(8.0f * s);
	const int32_t cells = (int32_t)n + (total_count > n ? 1 : 0);
	const int32_t width = p->pixels.right - p->pixels.left - 2 * pad;
	if (cells == 0 || width < cells + (cells - 1) * gap)
	{
		return;
	}
	const int32_t fit = (width - (cells - 1) * gap) / cells;
	const int32_t thumb_s = fit < (int32_t)(56.0f * s) ? fit : (int32_t)(56.0f * s);
	int32_t x = p->pixels.left + pad;
	const int32_t top = p->pixels.top + (p->pixels.bottom - p->pixels.top - thumb_s) / 2;

	for (size_t i = 0; i < n; i++)
	{
		const ld_rect box = {x, top, x + thumb_s, top + thumb_s};
		draw_list_fill_rounded_rect(p->rec, box, (int32_t)(4.0f * s), ui_color_draw(theme->raised));
		iw3_preview_strip_draw(strip, i, p->rec, box);
		x += thumb_s + gap;
	}
	if (total_count > n)
	{
		const ld_rect box = {x, top, x + thumb_s, top + thumb_s};
		draw_list_fill_rounded_rect(p->rec, box, (int32_t)(4.0f * s), ui_color_draw(theme->badge));
	}
}

/* ---- 1. Copy / Move folder search dialog --------------------------------------------------------------------- */

enum
{
	IW3_FS_TITLE = 2,
	IW3_FS_MESSAGE,
	IW3_FS_PREVIEWS,
	IW3_FS_EDIT,
	IW3_FS_BROWSE,
	IW3_FS_LIST,
	IW3_FS_STATUS,
	IW3_FS_CHECK_OPEN,
	IW3_FS_ACCEPT,
	IW3_FS_CANCEL,
	IW3_FS_CAPTION_CLOSE
};

typedef struct iw3_folder_candidate
{
	dd_string path;    /* interned */
	dd_string name;    /* interned */
	dd_string parent;  /* interned */
	dd_string badge;   /* interned */
	dd_string section; /* interned */
	uint32_t icon;
	int32_t group_rank;
	int32_t weight;
} iw3_folder_candidate;

typedef struct iw3_folder_list_row
{
	uint64_t key;
	uint32_t icon;
	dd_string name;
	dd_string parent;
	dd_string badge;
	dd_string path;
	uint8_t ui_state;
	uint8_t reserved[7];
} iw3_folder_list_row;

static const ui_field iw3_folder_list_fields[] = {
	{.use = UI_USE_KEY, .type = UI_TYPE_U64, .at = offsetof(iw3_folder_list_row, key)},
	{.use = UI_USE_ICON, .type = UI_TYPE_U32, .at = offsetof(iw3_folder_list_row, icon)},
	{.use = UI_USE_TITLE, .type = UI_TYPE_STRING, .at = offsetof(iw3_folder_list_row, name)},
	{.use = UI_USE_SUBTITLE, .type = UI_TYPE_STRING, .at = offsetof(iw3_folder_list_row, parent)},
	{.use = UI_USE_BADGE, .type = UI_TYPE_STRING, .at = offsetof(iw3_folder_list_row, badge)},
	{.use = UI_USE_STATE, .type = UI_TYPE_U8, .at = offsetof(iw3_folder_list_row, ui_state)},
};

typedef struct iw3_folder_search_block
{
	ui_view view;
	ui_box_state caption;
	ui_button_state caption_close;
	ui_separator_state sep;
	ui_label_state title;
	char title_buf[IW3_LINE_CAP];
	ui_label_state message;
	char message_buf[IW3_MESSAGE_CAP];
	ui_canvas_state previews;
	ui_edit_state edit;
	char edit_buf[IW3_PATH_CAP];
	char edit_undo[IW3_PATH_CAP];
	ui_button_state browse;
	ui_list_state list;
	ui_label_state status;
	char status_buf[IW3_LINE_CAP];
	ui_check_state check_open;
	char check_buf[128];
	ui_button_state accept;
	char accept_buf[64];
	ui_button_state cancel;
	char cancel_buf[64];
} iw3_folder_search_block;

static const ui_def iw3_folder_search_def[] = {
	{.kind = UI_COLUMN, .children = 7, .pad = 16, .gap = IW3_GAP_GROUP},
	{.kind = UI_ROW, .children = 2, .flags = UI_CAPTION, .state = offsetof(iw3_folder_search_block, caption)},
	{.kind = UI_LABEL,
     .id = IW3_FS_TITLE,
     .grow = 1,
     .state = offsetof(iw3_folder_search_block, title),
     .buffer = offsetof(iw3_folder_search_block, title_buf),
     .capacity = sizeof(((iw3_folder_search_block*)0)->title_buf),
     .style = UI_TEXT_HEADING},
	{.kind = UI_BUTTON,
     .id = IW3_FS_CAPTION_CLOSE,
     .icon = IW3_ICON_CLOSE,
     .text = DD_STR("Close"),
     .width = 32,
     .height = 32,
     .style = UI_BUTTON_ICON,
     .flags = UI_NO_FOCUS | UI_BUTTON_ICON_ONLY,
     .state = offsetof(iw3_folder_search_block, caption_close)},
	{.kind = UI_ROW, .children = 2, .gap = 12},
	{.kind = UI_CANVAS,
     .id = IW3_FS_PREVIEWS,
     .width = 196,
     .height = 68,
     .state = offsetof(iw3_folder_search_block, previews)},
	{.kind = UI_LABEL,
     .id = IW3_FS_MESSAGE,
     .grow = 1,
     .state = offsetof(iw3_folder_search_block, message),
     .buffer = offsetof(iw3_folder_search_block, message_buf),
     .capacity = sizeof(((iw3_folder_search_block*)0)->message_buf),
     .flags = UI_WRAP},
	{.kind = UI_ROW, .children = 2, .gap = 8},
	{.kind = UI_EDIT,
     .id = IW3_FS_EDIT,
     .text = DD_STR("Search folders or enter a path"),
     .grow = 1,
     .state = offsetof(iw3_folder_search_block, edit),
     .buffer = offsetof(iw3_folder_search_block, edit_buf),
     .capacity = sizeof(((iw3_folder_search_block*)0)->edit_buf),
     .extra = offsetof(iw3_folder_search_block, edit_undo),
     .extra_capacity = sizeof(((iw3_folder_search_block*)0)->edit_undo),
     .style = UI_EDIT_SEARCH,
     .flags = UI_FOCUSABLE},
	{.kind = UI_BUTTON,
     .id = IW3_FS_BROWSE,
     .width = 32,
     .icon = IW3_ICON_FOLDER,
     .state = offsetof(iw3_folder_search_block, browse),
     .text = DD_STR("Choose the destination folder"),
     .style = UI_BUTTON_ICON,
     .flags = UI_FOCUSABLE | UI_TOOLTIP | UI_BUTTON_ICON_ONLY},
	{.kind = UI_LIST,
     .id = IW3_FS_LIST,
     .height = 300,
     .grow = 1,
     .state = offsetof(iw3_folder_search_block, list),
     .flags = UI_BORDER | UI_FOCUSABLE},
	{.kind = UI_LABEL,
     .id = IW3_FS_STATUS,
     .state = offsetof(iw3_folder_search_block, status),
     .buffer = offsetof(iw3_folder_search_block, status_buf),
     .capacity = sizeof(((iw3_folder_search_block*)0)->status_buf),
     .style = UI_TEXT_MUTED,
     .flags = UI_WRAP},
	{.kind = UI_SEPARATOR, .state = offsetof(iw3_folder_search_block, sep)},
	{.kind = UI_ROW, .children = 3, .gap = 8},
	{.kind = UI_CHECK,
     .id = IW3_FS_CHECK_OPEN,
     .grow = 1,
     .state = offsetof(iw3_folder_search_block, check_open),
     .buffer = offsetof(iw3_folder_search_block, check_buf),
     .capacity = sizeof(((iw3_folder_search_block*)0)->check_buf)},
	{.kind = UI_BUTTON,
     .id = IW3_FS_ACCEPT,
     .min_width = 88,
     .state = offsetof(iw3_folder_search_block, accept),
     .buffer = offsetof(iw3_folder_search_block, accept_buf),
     .capacity = sizeof(((iw3_folder_search_block*)0)->accept_buf),
     .flags = UI_PRIMARY},
	{.kind = UI_BUTTON,
     .id = IW3_FS_CANCEL,
     .text = DD_STR("Cancel"),
     .min_width = 88,
     .state = offsetof(iw3_folder_search_block, cancel),
     .buffer = offsetof(iw3_folder_search_block, cancel_buf),
     .capacity = sizeof(((iw3_folder_search_block*)0)->cancel_buf),
     .flags = UI_CANCEL},
};

static const ui_view folder_search_view = {
	.def = iw3_folder_search_def,
	.count = (uint32_t)(sizeof iw3_folder_search_def / sizeof iw3_folder_search_def[0]),
	.size = (uint32_t)sizeof(iw3_folder_search_block),
	.name = DD_STR("folder_search_dialog"),
};

typedef struct iw3_folder_search_state
{
	iw3_folder_search_block block;
	bool open;
	bool move;
	bool synthetic;
	dd_string destination; /* interned, set only by explicit acceptance */
	uint32_t gen;
	dd_string current_folder;
	iw3_folder_pick_fn* fn;
	void* ctx;

	iw3_preview_strip previews;
	size_t total_selected;

	iw3_array base;  /* iw3_folder_candidate */
	iw3_array extra; /* iw3_folder_candidate */
	iw3_array live;  /* iw3_folder_candidate */
	dd_string live_query;
	dd_string top_match;
	iw3_folder_list_row rows[IW3_DLG_MAX_RANKED];
	size_t row_count;
	bool initial_query;
	bool explicit_path;
} iw3_folder_search_state;

static iw3_folder_search_state fs_state;
static const dd_string browse_folder_label = DD_STR("Choose the destination folder");

static void reset_folder_search(void)
{
	const uint32_t gen = fs_state.gen + 1u;
	const uint64_t view_generation = fs_state.block.view.generation;
	memset(&fs_state, 0, sizeof fs_state);
	fs_state.gen = gen;
	fs_state.block.view = folder_search_view;
	/* The same view block is reused, so each show must advance its posted-result identity. */
	fs_state.block.view.generation = view_generation;
}

static int32_t chooser_key_step(const ui_event* e)
{
	if (e->in.input.kind != UI_IN_KEY_DOWN || (e->in.input.mods & UI_MOD_MASK) != 0)
	{
		return 0;
	}
	switch (e->in.input.key)
	{
	case UI_KEY_UP: return -1;
	case UI_KEY_DOWN: return 1;
	case UI_KEY_PAGE_UP: return -8;
	case UI_KEY_PAGE_DOWN: return 8;
	default: return 0;
	}
}

static size_t chooser_step_row(uint64_t key, size_t count, int32_t delta)
{
	const int32_t from = key > 0 && key <= count ? (int32_t)(key - 1) : 0;
	return (size_t)iw3_clamp_i32(from + delta, 0, (int32_t)(count - 1));
}

static iw3_folder_candidate make_folder_candidate(dd_string raw_path, dd_string badge, dd_string section, uint32_t icon,
                                                  int32_t group_rank, int32_t weight)
{
	char norm_buf[IW3_PATH_CAP];
	dd_string norm = iw3_cs("");
	normalize_folder_buf(raw_path, dd_slice_of(norm_buf, sizeof norm_buf), &norm);

	iw3_folder_candidate c;
	memset(&c, 0, sizeof c);
	c.path = iw3_intern(norm);

	dd_string name = sys_path_file_name(c.path);
	if (name.len == 0)
	{
		name = c.path;
	}
	c.name = iw3_intern(name);

	const dd_string parent = sys_path_folder(c.path);
	if (parent.len > 0)
	{
		c.parent = iw3_intern(parent);
	}
	else
	{
		c.parent = iw3_cs("");
	}

	c.badge = badge.len > 0 ? iw3_intern(badge) : iw3_cs("");
	c.section = section.len > 0 ? iw3_intern(section) : iw3_cs("");
	c.icon = icon;
	c.group_rank = group_rank;
	c.weight = weight;
	return c;
}

static void merge_candidate_list(iw3_array* unique, const iw3_array* src)
{
	const iw3_folder_candidate* items = (const iw3_folder_candidate*)src->p;
	for (size_t i = 0; i < src->count; i++)
	{
		const iw3_folder_candidate* c = &items[i];
		if (c->path.len == 0)
		{
			continue;
		}
		iw3_folder_candidate* existing = NULL;
		iw3_folder_candidate* u = (iw3_folder_candidate*)unique->p;
		for (size_t j = 0; j < unique->count; j++)
		{
			if (iw3_path_equal(u[j].path, c->path))
			{
				existing = &u[j];
				break;
			}
		}
		if (existing == NULL)
		{
			if (unique->count < IW3_DLG_MAX_CANDIDATES)
			{
				iw3_folder_candidate* slot = (iw3_folder_candidate*)iw3_array_push(unique);
				if (slot != NULL)
				{
					*slot = *c;
				}
			}
		}
		else
		{
			if (c->group_rank < existing->group_rank)
			{
				existing->group_rank = c->group_rank;
				existing->badge = c->badge;
				existing->section = c->section;
				existing->icon = c->icon;
			}
			const int32_t max_w = existing->weight > c->weight ? existing->weight : c->weight;
			const int32_t min_w = existing->weight < c->weight ? existing->weight : c->weight;
			existing->weight = max_w + min_w / 4;
		}
	}
}

typedef struct iw3_ranked_folder
{
	iw3_folder_candidate info;
	int32_t score;
} iw3_ranked_folder;

static int32_t cmp_ranked_initial(void* ctx, const void* a, const void* b)
{
	(void)ctx;
	const iw3_ranked_folder* ra = (const iw3_ranked_folder*)a;
	const iw3_ranked_folder* rb = (const iw3_ranked_folder*)b;
	if (ra->info.group_rank != rb->info.group_rank)
	{
		return ra->info.group_rank < rb->info.group_rank ? -1 : 1;
	}
	if (ra->score != rb->score)
	{
		return ra->score > rb->score ? -1 : 1;
	}
	return txt_icmp(ra->info.path, rb->info.path);
}

static int32_t cmp_ranked_query(void* ctx, const void* a, const void* b)
{
	(void)ctx;
	const iw3_ranked_folder* ra = (const iw3_ranked_folder*)a;
	const iw3_ranked_folder* rb = (const iw3_ranked_folder*)b;
	if (ra->score != rb->score)
	{
		return ra->score > rb->score ? -1 : 1;
	}
	if (ra->info.path.len != rb->info.path.len)
	{
		return ra->info.path.len < rb->info.path.len ? -1 : 1;
	}
	return txt_icmp(ra->info.path, rb->info.path);
}

static void bind_folder_rows(size_t at)
{
	for (size_t i = 0; i < fs_state.row_count; ++i)
	{
		fs_state.rows[i].ui_state = i == at ? UI_ITEM_SELECTED : 0;
	}
	fs_state.block.list.items.focus = at < fs_state.row_count ? fs_state.rows[at].key : 0;
	fs_state.block.list.items.focus_at = at < fs_state.row_count ? (uint32_t)at : 0;
	fs_state.block.list.items.anchor = fs_state.block.list.items.focus;
	const ui_binding binding = {
		.fields = iw3_folder_list_fields,
		.field_count = (uint32_t)(sizeof iw3_folder_list_fields / sizeof iw3_folder_list_fields[0]),
		.records = fs_state.rows,
		.count = (uint32_t)fs_state.row_count,
		.stride = (uint32_t)sizeof fs_state.rows[0],
	};
	(void)ui_bind(&fs_state.block.view, IW3_FS_LIST, binding);
}

static void refresh_folder_results(void)
{
	if (!fs_state.open)
	{
		return;
	}
	const dd_string raw_query = iw3_text_of(dd_view_of(fs_state.block.edit_buf, sizeof fs_state.block.edit_buf));
	const dd_string trimmed = trim_ascii(raw_query);
	const bool show_initial = fs_state.initial_query || trimmed.len == 0;

	iw3_array unique;
	iw3_array_init(&unique, sizeof(iw3_folder_candidate));
	merge_candidate_list(&unique, &fs_state.base);
	merge_candidate_list(&unique, &fs_state.extra);
	if (dd_string_eq(fs_state.live_query, raw_query))
	{
		merge_candidate_list(&unique, &fs_state.live);
	}

	iw3_array ranked;
	iw3_array_init(&ranked, sizeof(iw3_ranked_folder));

	const iw3_folder_candidate* u = (const iw3_folder_candidate*)unique.p;
	if (show_initial)
	{
		for (size_t i = 0; i < unique.count; i++)
		{
			if (fs_state.current_folder.len > 0 && iw3_path_equal(u[i].path, fs_state.current_folder))
			{
				continue;
			}
			if (u[i].group_rank >= 4 && u[i].badge.len == 0)
			{
				continue;
			}
			iw3_ranked_folder* r = (iw3_ranked_folder*)iw3_array_push(&ranked);
			if (r != NULL)
			{
				r->info = u[i];
				r->score = u[i].weight;
			}
		}
		(void)iw3_array_sort(&ranked, cmp_ranked_initial, NULL);
		if (ranked.count > 28)
		{
			ranked.count = 28;
		}
	}
	else
	{
		const bool path_query = looks_like_path_str(trimmed);
		_Alignas(8) uint8_t q_buf[4096];
		txt_fuzzy_query query;
		const bool has_query = txt_fuzzy_prepare(trimmed, dd_slice_of(q_buf, sizeof q_buf), &query) == DD_OK;
		uint8_t scratch_buf[4096];
		dd_arena scratch;
		dd_arena_init(&scratch, dd_slice_of(scratch_buf, sizeof scratch_buf));

		for (size_t i = 0; i < unique.count && has_query; i++)
		{
			int32_t match_score = 0;
			if (path_query)
			{
				if (txt_fuzzy_starts_with_folded(u[i].path, trimmed))
				{
					match_score = (1 << 20);
					if (u[i].path.len == trimmed.len)
					{
						match_score += (1 << 19);
					}
				}
				else
				{
					(void)txt_fuzzy_score_item(&query, u[i].name, u[i].parent, '\\', &scratch, &match_score, NULL);
				}
			}
			else
			{
				bool all_matched = query.terms.len > 0;
				int32_t total_score = 0;
				for (size_t t = 0; t < query.terms.len; t++)
				{
					const txt_fuzzy_term* term = &query.terms.p[t];
					size_t sub = 0;
					if (txt_ifind(u[i].name, term->text, &sub))
					{
						const bool word_start = sub == 0 ||
						                        !((u[i].name.p[sub - 1] >= '0' && u[i].name.p[sub - 1] <= '9') ||
						                          (u[i].name.p[sub - 1] >= 'A' && u[i].name.p[sub - 1] <= 'Z') ||
						                          (u[i].name.p[sub - 1] >= 'a' && u[i].name.p[sub - 1] <= 'z'));
						total_score += sub == 0 ? TXT_FUZZY_LABEL_PREFIX_SCORE
						                        : (word_start ? TXT_FUZZY_LABEL_SCORE + 4096 : TXT_FUZZY_LABEL_SCORE);
						continue;
					}
					if (txt_ifind(u[i].parent, term->text, &sub))
					{
						total_score += 2048;
						continue;
					}
					int32_t fscore = 0;
					if (txt_fuzzy_score(u[i].name, term, &scratch, &fscore, (dd_slice_u32){NULL, 0}, NULL) == DD_OK &&
					    fscore > 0)
					{
						total_score += fscore;
						continue;
					}
					all_matched = false;
					break;
				}
				if (all_matched && total_score > 0)
				{
					match_score = total_score;
					if (txt_icmp(u[i].name, trimmed) == 0)
					{
						match_score += (1 << 20);
					}
					else if (txt_fuzzy_starts_with_folded(u[i].name, trimmed))
					{
						match_score += (1 << 18);
					}
				}
			}
			if (match_score > 0)
			{
				iw3_ranked_folder* r = (iw3_ranked_folder*)iw3_array_push(&ranked);
				if (r != NULL)
				{
					r->info = u[i];
					r->score = match_score + u[i].weight * 4;
				}
			}
		}
		dd_arena_free(&scratch);
		(void)iw3_array_sort(&ranked, cmp_ranked_query, NULL);
		if (ranked.count > IW3_DLG_MAX_RANKED)
		{
			ranked.count = IW3_DLG_MAX_RANKED;
		}
	}

	fs_state.row_count = ranked.count;
	const iw3_ranked_folder* r = (const iw3_ranked_folder*)ranked.p;
	for (size_t i = 0; i < ranked.count; i++)
	{
		fs_state.rows[i].key = (uint64_t)(i + 1);
		fs_state.rows[i].icon = r[i].info.icon;
		fs_state.rows[i].name = r[i].info.name;
		fs_state.rows[i].parent = r[i].info.parent;
		fs_state.rows[i].badge = r[i].info.badge;
		fs_state.rows[i].path = r[i].info.path;
		fs_state.rows[i].ui_state = 0;
	}

	fs_state.top_match = fs_state.row_count > 0 ? fs_state.rows[0].path : iw3_cs("");

	bind_folder_rows(0);

	if (fs_state.row_count == 0)
	{
		if (trimmed.len > 0)
		{
			if (is_absolute_path_str(trimmed))
			{
				snprintf(fs_state.block.status_buf, sizeof fs_state.block.status_buf,
				         "No existing matching folder - press %s to create %.*s", fs_state.move ? "Move" : "Copy",
				         (int)trimmed.len, (const char*)trimmed.p);
			}
			else
			{
				iw3_text_copy(dd_slice_of(fs_state.block.status_buf, sizeof fs_state.block.status_buf),
				              iw3_cs("No matching folders. Type a full path or choose Browse."));
			}
		}
		else
		{
			iw3_text_copy(dd_slice_of(fs_state.block.status_buf, sizeof fs_state.block.status_buf),
			              iw3_cs("Type a folder name or path, or choose Browse."));
		}
		ui_show(&fs_state.block.view, IW3_FS_STATUS, true);
		ui_update(&fs_state.block.view, IW3_FS_STATUS);
	}
	else
	{
		ui_show(&fs_state.block.view, IW3_FS_STATUS, false);
	}

	iw3_array_free(&ranked);
	iw3_array_free(&unique);
}

/* Background scan message for Copy/Move folder search */
typedef struct iw3_fs_bg_req
{
	uint32_t gen;
	dd_string current_folder;
	iw3_array* extra_roots; /* heap-allocated iw3_array of dd_string */
} iw3_fs_bg_req;

typedef struct iw3_fs_bg_res
{
	uint32_t gen;
	iw3_array* items; /* heap-allocated iw3_array of iw3_folder_candidate */
} iw3_fs_bg_res;

static void free_extra_roots(iw3_array* roots)
{
	if (roots != NULL)
	{
		iw3_array_free(roots);
		dd_free(iw3_alloc(), roots, sizeof *roots);
	}
}

static void discard_fs_bg(dd_view_u8 payload)
{
	iw3_fs_bg_req req;
	memcpy(&req, payload.p, sizeof req);
	free_extra_roots(req.extra_roots);
}

static void discard_fs_bg_res(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_fs_bg_res))
	{
		return;
	}
	iw3_fs_bg_res res;
	memcpy(&res, payload.p, sizeof res);
	if (res.items != NULL)
	{
		iw3_array_free(res.items);
		dd_free(iw3_alloc(), res.items, sizeof(iw3_array));
	}
}

static void on_fs_bg_ui(dd_view_u8 payload);
static const iw3_disposable_task fs_bg_ui_task = {on_fs_bg_ui, discard_fs_bg_res};

static void on_fs_bg_ui(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_fs_bg_res))
	{
		return;
	}
	iw3_fs_bg_res message;
	memcpy(&message, payload.p, sizeof message);
	const iw3_fs_bg_res* const res = &message;
	if (res->items == NULL)
	{
		return;
	}
	if (fs_state.open && res->gen == fs_state.gen)
	{
		iw3_array_clear(&fs_state.extra);
		(void)iw3_array_copy(&fs_state.extra, res->items);
		refresh_folder_results();
	}
	iw3_array_free(res->items);
	dd_free(iw3_alloc(), res->items, sizeof(iw3_array));
}

static void on_fs_bg_worker(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_fs_bg_req))
	{
		return;
	}
	iw3_fs_bg_req message;
	memcpy(&message, payload.p, sizeof message);
	const iw3_fs_bg_req* const req = &message;
	iw3_array* out = (iw3_array*)dd_alloc(iw3_alloc(), sizeof(iw3_array));
	if (out == NULL)
	{
		free_extra_roots(req->extra_roots);
		return;
	}
	iw3_array_init(out, sizeof(iw3_folder_candidate));

	iw3_cancel dummy_cancel = {0};

	/* Siblings of current folder */
	const dd_string parent = req->current_folder.len > 0 ? sys_path_folder(req->current_folder) : iw3_cs("");
	if (parent.len > 0)
	{
		iw3_array subs;
		iw3_array_init(&subs, sizeof(iw3_folder));
		if (iw3_list_subfolders(parent, &dummy_cancel, 0, &subs) == DD_OK)
		{
			const iw3_folder* f = (const iw3_folder*)subs.p;
			size_t count = 0;
			for (size_t i = 0; i < subs.count && count < 64; i++)
			{
				if (iw3_path_equal(f[i].path, req->current_folder))
				{
					continue;
				}
				iw3_folder_candidate* c = (iw3_folder_candidate*)iw3_array_push(out);
				if (c != NULL)
				{
					*c = make_folder_candidate(f[i].path, iw3_cs("Sibling"), iw3_cs("Nearby"), IW3_ICON_FOLDER, 2,
					                           7600);
				}
				count++;
			}
		}
		iw3_array_free(&subs);
	}

	/* Immediate subfolders of seed roots / places */
	if (req->extra_roots != NULL)
	{
		const dd_string* roots = (const dd_string*)req->extra_roots->p;
		for (size_t r = 0; r < req->extra_roots->count && !iw3_async_exiting(); r++)
		{
			if (roots[r].len == 0)
			{
				continue;
			}
			iw3_array subs;
			iw3_array_init(&subs, sizeof(iw3_folder));
			if (iw3_list_subfolders(roots[r], &dummy_cancel, 0, &subs) == DD_OK)
			{
				const iw3_folder* f = (const iw3_folder*)subs.p;
				size_t count = 0;
				for (size_t i = 0; i < subs.count && count < 48; i++)
				{
					iw3_folder_candidate* c = (iw3_folder_candidate*)iw3_array_push(out);
					if (c != NULL)
					{
						*c = make_folder_candidate(f[i].path, iw3_cs(""), iw3_cs("Other"), IW3_ICON_FOLDER, 4, 4200);
					}
					count++;
				}
			}
			iw3_array_free(&subs);
		}
		free_extra_roots(req->extra_roots);
	}

	/* System drives / roots */
	if (!iw3_async_exiting())
	{
		iw3_array roots;
		iw3_array_init(&roots, sizeof(iw3_folder));
		if (iw3_folder_roots(&roots) == DD_OK)
		{
			const iw3_folder* f = (const iw3_folder*)roots.p;
			for (size_t i = 0; i < roots.count; i++)
			{
				iw3_folder_candidate* c = (iw3_folder_candidate*)iw3_array_push(out);
				if (c != NULL)
				{
					*c = make_folder_candidate(f[i].path, iw3_cs("Drive"), iw3_cs("Drives"), IW3_ICON_FOLDER, 4, 2400);
				}
			}
		}
		iw3_array_free(&roots);
	}

	const iw3_fs_bg_res res = {.gen = req->gen, .items = out};
	if (iw3_ui_post_disposable(&fs_bg_ui_task, IW3_PAYLOAD(res)) != DD_OK)
	{
		iw3_array_free(out);
		dd_free(iw3_alloc(), out, sizeof(iw3_array));
	}
}

static const iw3_disposable_task fs_bg_task = {on_fs_bg_worker, discard_fs_bg};

typedef struct iw3_fs_live_req
{
	uint32_t gen;
	dd_string query; /* interned */
} iw3_fs_live_req;

typedef struct iw3_fs_live_res
{
	uint32_t gen;
	dd_string query;
	iw3_array* items;
} iw3_fs_live_res;

static void discard_fs_live_res(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_fs_live_res))
	{
		return;
	}
	iw3_fs_live_res res;
	memcpy(&res, payload.p, sizeof res);
	if (res.items != NULL)
	{
		iw3_array_free(res.items);
		dd_free(iw3_alloc(), res.items, sizeof(iw3_array));
	}
}

static void on_fs_live_ui(dd_view_u8 payload);
static const iw3_disposable_task fs_live_ui_task = {on_fs_live_ui, discard_fs_live_res};

static void on_fs_live_ui(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_fs_live_res))
	{
		return;
	}
	iw3_fs_live_res message;
	memcpy(&message, payload.p, sizeof message);
	const iw3_fs_live_res* const res = &message;
	if (res->items == NULL)
	{
		return;
	}
	if (fs_state.open && res->gen == fs_state.gen)
	{
		iw3_array_clear(&fs_state.live);
		(void)iw3_array_copy(&fs_state.live, res->items);
		fs_state.live_query = res->query;
		refresh_folder_results();
	}
	iw3_array_free(res->items);
	dd_free(iw3_alloc(), res->items, sizeof(iw3_array));
}

static void on_fs_live_worker(dd_view_u8 payload)
{
	if (payload.len != sizeof(iw3_fs_live_req))
	{
		return;
	}
	iw3_fs_live_req message;
	memcpy(&message, payload.p, sizeof message);
	const iw3_fs_live_req* const req = &message;
	const dd_string trimmed = trim_ascii(req->query);
	if (trimmed.len == 0)
	{
		return;
	}

	iw3_array* out = (iw3_array*)dd_alloc(iw3_alloc(), sizeof(iw3_array));
	if (out == NULL)
	{
		return;
	}
	iw3_array_init(out, sizeof(iw3_folder_candidate));
	iw3_cancel dummy_cancel = {0};

	if (dlg_folder_exists(trimmed))
	{
		iw3_array subs;
		iw3_array_init(&subs, sizeof(iw3_folder));
		if (iw3_list_subfolders(trimmed, &dummy_cancel, 0, &subs) == DD_OK)
		{
			const iw3_folder* f = (const iw3_folder*)subs.p;
			size_t count = 0;
			for (size_t i = 0; i < subs.count && count < 128; i++)
			{
				iw3_folder_candidate* c = (iw3_folder_candidate*)iw3_array_push(out);
				if (c != NULL)
				{
					*c = make_folder_candidate(f[i].path, iw3_cs(""), iw3_cs("Folder"), IW3_ICON_FOLDER, 4, 3200);
				}
				count++;
			}
		}
		iw3_array_free(&subs);
	}

	const bool ends_sep = trimmed.p[trimmed.len - 1] == '\\' || trimmed.p[trimmed.len - 1] == '/';
	if (!ends_sep)
	{
		const dd_string parent = sys_path_folder(trimmed);
		if (parent.len > 0 && dlg_folder_exists(parent))
		{
			iw3_array subs;
			iw3_array_init(&subs, sizeof(iw3_folder));
			if (iw3_list_subfolders(parent, &dummy_cancel, 0, &subs) == DD_OK)
			{
				const iw3_folder* f = (const iw3_folder*)subs.p;
				size_t count = 0;
				for (size_t i = 0; i < subs.count && count < 128; i++)
				{
					iw3_folder_candidate* c = (iw3_folder_candidate*)iw3_array_push(out);
					if (c != NULL)
					{
						*c = make_folder_candidate(f[i].path, iw3_cs(""), iw3_cs("Folder"), IW3_ICON_FOLDER, 4, 3200);
					}
					count++;
				}
			}
			iw3_array_free(&subs);
		}
	}

	const iw3_fs_live_res res = {.gen = req->gen, .query = req->query, .items = out};
	if (iw3_ui_post_disposable(&fs_live_ui_task, IW3_PAYLOAD(res)) != DD_OK)
	{
		iw3_array_free(out);
		dd_free(iw3_alloc(), out, sizeof(iw3_array));
	}
}

static dd_string resolve_folder_search_destination(uint64_t row, dd_slice_u8 out)
{
	const dd_string activated = iw3_folder_search_row_path(row);
	if (activated.len != 0 && !fs_state.explicit_path)
	{
		return iw3_text_copy(out, activated);
	}
	const dd_string raw = iw3_text_of(dd_view_of(fs_state.block.edit_buf, sizeof fs_state.block.edit_buf));
	dd_string norm = iw3_cs("");
	normalize_folder_buf(raw, out, &norm);
	if (qualified_transfer_folder_str(norm))
	{
		return norm;
	}
	const dd_string path = iw3_folder_search_row_path(row != 0 ? row : fs_state.block.list.items.focus);
	return iw3_text_copy(out, path.len != 0 ? path : fs_state.top_match);
}

static void accept_folder_search(ui_view* view, uint64_t row)
{
	if (!fs_state.open || fs_state.destination.len != 0 || (row != 0 && row > fs_state.row_count))
	{
		return;
	}
	char dest_buf[IW3_PATH_CAP];
	const dd_string dest = resolve_folder_search_destination(row, dd_slice_of(dest_buf, sizeof dest_buf));
	if (!qualified_transfer_folder_str(dest))
	{
		iw3_text_copy(dd_slice_of(fs_state.block.status_buf, sizeof fs_state.block.status_buf),
		              iw3_cs("Enter a full destination folder path or choose a matching folder."));
		ui_show(view, IW3_FS_STATUS, true);
		ui_update(view, IW3_FS_STATUS);
		return;
	}
	fs_state.destination = iw3_intern(dest);
	if (fs_state.destination.len == 0)
	{
		(void)ui_set_text(view, IW3_FS_STATUS, iw3_cs("Could not keep the destination path."));
		ui_show(view, IW3_FS_STATUS, true);
		return;
	}
	ui_view_close(view);
}

static uint32_t folder_search_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply)
{
	(void)app;

	switch (e->type)
	{
	case UI_EV_PAINT:
		if (e->id == IW3_FS_PREVIEWS)
		{
			paint_preview_strip(&e->in.paint, &fs_state.previews, fs_state.total_selected);
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_EV_CHANGE:
		if (e->id == IW3_FS_EDIT)
		{
			fs_state.initial_query = false;
			fs_state.explicit_path = true;
			refresh_folder_results();
			const dd_string q = iw3_text_of(dd_view_of(fs_state.block.edit_buf, sizeof fs_state.block.edit_buf));
			if (!fs_state.synthetic && looks_like_path_str(q))
			{
				const iw3_fs_live_req req = {.gen = fs_state.gen, .query = iw3_intern(q)};
				/* Unchecked: refused, the live rows are missing until the next keystroke. */
				(void)iw3_async_post(IW3_QUEUE_SHELL, on_fs_live_worker, IW3_PAYLOAD(req));
			}
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_EV_SELECT:
		if (e->id == IW3_FS_LIST && e->item > 0)
		{
			const dd_string path = iw3_folder_search_row_path(e->item);
			if (path.len > 0)
			{
				fs_state.explicit_path = false;
				(void)ui_set_text(view, IW3_FS_EDIT, path);
			}
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_EV_OPEN:
		if (e->id == IW3_FS_LIST && e->item > 0 && e->via != UI_VIA_NONE)
		{
			accept_folder_search(view, e->item);
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_EV_COMMIT:
		/* Focus loss commits the edit too, but only Enter accepts the dialog. */
		if (e->id == IW3_FS_EDIT && e->via == UI_VIA_KEY)
		{
			accept_folder_search(view, 0);
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_EV_PRESS:
		if (e->id == IW3_FS_BROWSE)
		{
			if (fs_state.synthetic)
			{
				return UI_DONE;
			}
			const dd_string cur = iw3_text_of(dd_view_of(fs_state.block.edit_buf, sizeof fs_state.block.edit_buf));
			const pf_file_dialog dlg = {
				.kind = PF_DIALOG_FOLDER,
				.window = IW3_WINDOW_MAIN,
				.view = view,
				.token = IW3_POST_TOKEN_BROWSE_FOLDER,
				.generation = view->generation,
				.title = browse_folder_label,
				.folder = cur.len > 0 ? cur : fs_state.current_folder,
			};
			(void)pf_file_dialog_show(&dlg);
			return UI_DONE;
		}
		if (e->id == IW3_FS_ACCEPT && e->via != UI_VIA_NONE)
		{
			accept_folder_search(view, 0);
			return UI_DONE;
		}
		if (e->id == IW3_FS_CANCEL || e->id == IW3_FS_CAPTION_CLOSE)
		{
			ui_view_close(view);
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_EV_POSTED:
		if (e->in.posted.token == IW3_POST_TOKEN_BROWSE_FOLDER && e->in.posted.generation == view->generation)
		{
			const dd_string chosen = iw3_single_picker_path(e->in.posted.payload);
			if (chosen.len >= sizeof fs_state.block.edit_buf)
			{
				(void)ui_set_text(view, IW3_FS_STATUS, iw3_cs("The chosen destination path is too long."));
				ui_show(view, IW3_FS_STATUS, true);
			}
			else if (chosen.len > 0 && ui_set_text(view, IW3_FS_EDIT, chosen) == DD_OK)
			{
				fs_state.initial_query = false;
				fs_state.explicit_path = true;
				refresh_folder_results();
			}
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_Q_TOOLTIP:
		if (e->id == IW3_FS_BROWSE)
		{
			(void)ui_reply_text(reply, browse_folder_label);
			return UI_ANSWERED;
		}
		return UI_DEFAULT;

	case UI_EV_KEY:
		if (e->id == IW3_FS_EDIT && fs_state.row_count != 0)
		{
			const int32_t step = chooser_key_step(e);
			if (step != 0)
			{
				const size_t at = chooser_step_row(fs_state.block.list.items.focus, fs_state.row_count, step);
				bind_folder_rows(at);
				fs_state.explicit_path = false;
				(void)ui_set_text(view, IW3_FS_EDIT, fs_state.rows[at].path);
				ui_reveal(view, IW3_FS_LIST, fs_state.rows[at].key);
				return UI_DONE;
			}
		}
		return UI_DEFAULT;

	case UI_EV_CANCEL: ui_view_close(view); return UI_DONE;

	case UI_EV_CLOSED:
	{
		iw3_folder_pick_fn* const fn = fs_state.fn;
		void* const ctx = fs_state.ctx;
		const dd_string dest = fs_state.destination;
		const bool open_dest = fs_state.block.check_open.value != 0;

		ui_unbind(&fs_state.block.view, IW3_FS_LIST);
		iw3_dialog_untrack(view);
		iw3_preview_strip_clear(&fs_state.previews);
		iw3_array_free(&fs_state.base);
		iw3_array_free(&fs_state.extra);
		iw3_array_free(&fs_state.live);
		fs_state.open = false;
		fs_state.fn = NULL;
		fs_state.ctx = NULL;
		fs_state.row_count = 0;
		fs_state.destination = iw3_string_empty();

		if (fn != NULL)
		{
			fn(ctx, dest.len != 0, dest, open_dest);
		}
		return UI_DONE;
	}

	default: return UI_DEFAULT;
	}
}

static dd_status show_folder_search(ui_window* w, dd_string title)
{
	iw3_text_copy(dd_slice_of(fs_state.block.title_buf, sizeof fs_state.block.title_buf), title);
	const ui_dialog_desc desc = {.title = title,
	                             .size = {600.0f, 540.0f},
	                             .flags = UI_DIALOG_MODAL | UI_DIALOG_DRAWN_CAPTION};
	const dd_status result = ui_dialog_show(w, &fs_state.block.view, folder_search_fn, NULL, &desc);
	if (result != DD_OK)
	{
		return result;
	}
	fs_state.open = true;
	iw3_dialog_track(&fs_state.block.view, false);
	iw3_preview_strip_publish(&fs_state.previews, pf_textures());
	ui_show(&fs_state.block.view, IW3_FS_PREVIEWS, fs_state.previews.count > 0);
	refresh_folder_results();
	(void)ui_focus(&fs_state.block.view, IW3_FS_EDIT);
	fs_state.block.edit.line.anchor = 0;
	fs_state.block.edit.line.caret = fs_state.block.edit.line.len;
	ui_update_view(&fs_state.block.view);
	return DD_OK;
}

void iw3_dialog_folder_search(bool move, dd_view_string selected, uint64_t total_size, iw3_folder_pick_fn* fn,
                              void* ctx)
{
	ui_window* const w = iw3_frame_window();
	if (w == NULL)
	{
		if (fn != NULL)
		{
			fn(ctx, false, iw3_cs(""), false);
		}
		return;
	}

	if (fs_state.open)
	{
		ui_view_close(&fs_state.block.view);
	}

	iw3_app_state* const app = iw3_app_state_get();

	reset_folder_search();
	fs_state.move = move;
	fs_state.current_folder = app->folder;
	fs_state.fn = fn;
	fs_state.ctx = ctx;
	fs_state.initial_query = true;
	fs_state.total_selected = selected.len;

	iw3_array_init(&fs_state.base, sizeof(iw3_folder_candidate));
	iw3_array_init(&fs_state.extra, sizeof(iw3_folder_candidate));
	iw3_array_init(&fs_state.live, sizeof(iw3_folder_candidate));

	load_preview_thumbnails(selected, fs_state.previews.images, &fs_state.previews.count);

	iw3_array* extra_roots = (iw3_array*)dd_alloc(iw3_alloc(), sizeof(iw3_array));
	if (extra_roots != NULL)
	{
		iw3_array_init(extra_roots, sizeof(dd_string));
	}

	/* Recents */
	for (size_t i = 0; i < app->recent_transfer_count; i++)
	{
		const int32_t bonus = (i < 20 ? (int32_t)(20 - i) : 0) * 200;
		iw3_folder_candidate* c = (iw3_folder_candidate*)iw3_array_push(&fs_state.base);
		if (c != NULL)
		{
			*c = make_folder_candidate(app->recent_transfer_folders[i], iw3_cs("Recent"), iw3_cs("Recent"),
			                           IW3_ICON_FOLDER, 0, 10000 + bonus);
		}
		if (extra_roots != NULL && i < 6)
		{
			dd_string* r = (dd_string*)iw3_array_push(extra_roots);
			if (r != NULL)
			{
				*r = app->recent_transfer_folders[i];
			}
		}
	}

	/* Favorites */
	for (size_t i = 0; i < app->shortcut_count; i++)
	{
		if (iw3_frame_is_place_folder(app->shortcuts[i]))
		{
			continue;
		}
		iw3_folder_candidate* c = (iw3_folder_candidate*)iw3_array_push(&fs_state.base);
		if (c != NULL)
		{
			*c = make_folder_candidate(app->shortcuts[i], iw3_cs("Favorite"), iw3_cs("Favorites"), IW3_ICON_STAR_FILLED,
			                           1, 9000);
		}
		if (extra_roots != NULL && extra_roots->count < 12)
		{
			dd_string* r = (dd_string*)iw3_array_push(extra_roots);
			if (r != NULL)
			{
				*r = app->shortcuts[i];
			}
		}
	}

	/* Subfolders of current folder */
	const iw3_folder_item* vis = (const iw3_folder_item*)app->collection.visible_items.p;
	for (size_t i = 0; i < app->collection.visible_items.count; i++)
	{
		if (vis[i].kind != IW3_ITEM_FOLDER)
		{
			continue;
		}
		iw3_folder_candidate* c = (iw3_folder_candidate*)iw3_array_push(&fs_state.base);
		if (c != NULL)
		{
			*c = make_folder_candidate(vis[i].path, iw3_cs("Subfolder"), iw3_cs("Nearby"), IW3_ICON_FOLDER, 2, 8200);
		}
	}

	/* Parent folder */
	const dd_string parent = app->folder.len > 0 ? sys_path_folder(app->folder) : iw3_cs("");
	if (parent.len > 0)
	{
		iw3_folder_candidate* c = (iw3_folder_candidate*)iw3_array_push(&fs_state.base);
		if (c != NULL)
		{
			*c = make_folder_candidate(parent, iw3_cs("Parent"), iw3_cs("Nearby"), IW3_ICON_FOLDER, 2, 7000);
		}
	}

	/* Navigation history */
	const size_t hist_count = iw3_history_state_size(&app->history);
	const dd_string* hist_entries = (const dd_string*)app->history.entries.p;
	for (size_t i = 0; i < hist_count && i < 16; i++)
	{
		const dd_string hp = hist_entries[hist_count - 1 - i];
		if (hp.len == 0 || iw3_path_equal(hp, app->folder))
		{
			continue;
		}
		iw3_folder_candidate* c = (iw3_folder_candidate*)iw3_array_push(&fs_state.base);
		if (c != NULL)
		{
			*c = make_folder_candidate(hp, iw3_cs("Visited"), iw3_cs("Recent"), IW3_ICON_FOLDER, 0,
			                           6400 - (int32_t)i * 120);
		}
	}

	/* Folder tree rows */
	const iw3_folder_tree_model* tree = iw3_folder_tree_model_get();
	if (tree != NULL)
	{
		const iw3_folder_row* trows = (const iw3_folder_row*)tree->rows.p;
		for (size_t i = 0; i < tree->rows.count; i++)
		{
			iw3_folder_candidate* c = (iw3_folder_candidate*)iw3_array_push(&fs_state.base);
			if (c != NULL)
			{
				*c = make_folder_candidate(trows[i].folder.path, trows[i].folder.drive ? iw3_cs("Drive") : iw3_cs(""),
				                           iw3_cs("Other"), IW3_ICON_FOLDER, 4, 3400);
			}
		}
	}

	/* Places */
	for (size_t i = 0; i < app->place_count; i++)
	{
		iw3_folder_candidate* c = (iw3_folder_candidate*)iw3_array_push(&fs_state.base);
		if (c != NULL)
		{
			*c = make_folder_candidate(app->places[i].path, iw3_cs("Place"), iw3_cs("Places"), IW3_ICON_FOLDER, 3,
			                           5400);
		}
		if (extra_roots != NULL)
		{
			dd_string* r = (dd_string*)iw3_array_push(extra_roots);
			if (r != NULL)
			{
				*r = app->places[i].path;
			}
		}
	}

	char home_buf[IW3_PATH_CAP];
	dd_string home = iw3_cs("");
	if (sys_known_folder_path(SYS_KNOWN_HOME, dd_slice_of(home_buf, sizeof home_buf), &home, NULL) == DD_OK &&
	    home.len > 0)
	{
		iw3_folder_candidate* c = (iw3_folder_candidate*)iw3_array_push(&fs_state.base);
		if (c != NULL)
		{
			*c = make_folder_candidate(home, iw3_cs("Place"), iw3_cs("Places"), IW3_ICON_FOLDER, 3, 5000);
		}
	}

	const dd_string title = move ? iw3_cs("Move to") : iw3_cs("Copy to");

	char size_buf[64];
	const dd_string sz = iw3_format_size(total_size, dd_slice_of(size_buf, sizeof size_buf));
	if (selected.len == 1)
	{
		const dd_string fname = sys_path_file_name(selected.p[0]);
		snprintf(fs_state.block.message_buf, sizeof fs_state.block.message_buf, "%.*s (%.*s)", (int)fname.len,
		         (const char*)fname.p, (int)sz.len, (const char*)sz.p);
	}
	else
	{
		snprintf(fs_state.block.message_buf, sizeof fs_state.block.message_buf, "%zu items selected (%.*s)",
		         selected.len, (int)sz.len, (const char*)sz.p);
	}

	const dd_string seeded = app->recent_transfer_count > 0 ? app->recent_transfer_folders[0]
	                                                        : app->last_transfer_folder;
	iw3_text_copy(dd_slice_of(fs_state.block.edit_buf, sizeof fs_state.block.edit_buf), seeded);

	iw3_text_copy(dd_slice_of(fs_state.block.check_buf, sizeof fs_state.block.check_buf),
	              iw3_cs("&Open folder afterwards"));
	fs_state.block.check_open.value = app->open_destination_after_transfer ? UI_CHECK_ON : UI_CHECK_OFF;

	iw3_text_copy(dd_slice_of(fs_state.block.accept_buf, sizeof fs_state.block.accept_buf),
	              move ? iw3_cs("Move") : iw3_cs("Copy"));
	iw3_text_copy(dd_slice_of(fs_state.block.cancel_buf, sizeof fs_state.block.cancel_buf), iw3_cs("Cancel"));

	if (show_folder_search(w, title) != DD_OK)
	{
		iw3_preview_strip_clear(&fs_state.previews);
		iw3_array_free(&fs_state.base);
		iw3_array_free(&fs_state.extra);
		iw3_array_free(&fs_state.live);
		if (extra_roots != NULL)
		{
			iw3_array_free(extra_roots);
			dd_free(iw3_alloc(), extra_roots, sizeof(iw3_array));
		}
		if (fn != NULL)
		{
			fn(ctx, false, iw3_cs(""), false);
		}
		return;
	}

	const iw3_fs_bg_req bg_req = {.gen = fs_state.gen, .current_folder = app->folder, .extra_roots = extra_roots};
	if (iw3_async_post_disposable(IW3_QUEUE_SHELL, &fs_bg_task, IW3_PAYLOAD(bg_req)) != DD_OK)
	{
		free_extra_roots(extra_roots);
	}
}

/* ---- 2. Open with chooser dialog ----------------------------------------------------------------------------- */

enum
{
	IW3_OW_TITLE = 2,
	IW3_OW_MESSAGE,
	IW3_OW_PREVIEWS,
	IW3_OW_EDIT,
	IW3_OW_LIST,
	IW3_OW_STATUS,
	IW3_OW_ACCEPT,
	IW3_OW_CANCEL,
	IW3_OW_CAPTION_CLOSE
};

typedef enum iw3_ow_action
{
	IW3_OW_ACT_TOOL = 0,
	IW3_OW_ACT_EDIT,
	IW3_OW_ACT_CONVERT,
	IW3_OW_ACT_RENAME,
	IW3_OW_ACT_COPY,
	IW3_OW_ACT_MOVE,
	IW3_OW_ACT_ROTATE_LEFT,
	IW3_OW_ACT_ROTATE_RIGHT,
	IW3_OW_ACT_SHOW_IN_FOLDER
} iw3_ow_action;

typedef struct iw3_ow_entry
{
	dd_string name;
	dd_string description;
	dd_string badge;
	uint32_t icon;
	char key[64];
	iw3_ow_action action;
	iw3_installed_tool tool;
	int32_t weight;
	int32_t uses;
} iw3_ow_entry;

typedef struct iw3_ow_row
{
	uint64_t key;
	uint32_t icon;
	dd_string name;
	dd_string description;
	dd_string badge;
	size_t entry_index;
	uint8_t ui_state;
	uint8_t reserved[7];
} iw3_ow_row;

static const ui_field iw3_ow_fields[] = {
	{.use = UI_USE_KEY, .type = UI_TYPE_U64, .at = offsetof(iw3_ow_row, key)},
	{.use = UI_USE_ICON, .type = UI_TYPE_U32, .at = offsetof(iw3_ow_row, icon)},
	{.use = UI_USE_TITLE, .type = UI_TYPE_STRING, .at = offsetof(iw3_ow_row, name)},
	{.use = UI_USE_SUBTITLE, .type = UI_TYPE_STRING, .at = offsetof(iw3_ow_row, description)},
	{.use = UI_USE_BADGE, .type = UI_TYPE_STRING, .at = offsetof(iw3_ow_row, badge)},
	{.use = UI_USE_STATE, .type = UI_TYPE_U8, .at = offsetof(iw3_ow_row, ui_state)},
};

typedef struct iw3_ow_block
{
	ui_view view;
	ui_box_state caption;
	ui_button_state caption_close;
	ui_separator_state sep;
	ui_label_state title;
	char title_buf[IW3_LINE_CAP];
	ui_label_state message;
	char message_buf[IW3_MESSAGE_CAP];
	ui_canvas_state previews;
	ui_edit_state edit;
	char edit_buf[IW3_LINE_CAP];
	char edit_undo[IW3_LINE_CAP];
	ui_list_state list;
	ui_label_state status;
	char status_buf[IW3_LINE_CAP];
	ui_button_state accept;
	char accept_buf[64];
	ui_button_state cancel;
	char cancel_buf[64];
} iw3_ow_block;

static const ui_def iw3_ow_def[] = {
	{.kind = UI_COLUMN, .children = 7, .pad = 16, .gap = IW3_GAP_GROUP},
	{.kind = UI_ROW, .children = 2, .flags = UI_CAPTION, .state = offsetof(iw3_ow_block, caption)},
	{.kind = UI_LABEL,
     .id = IW3_OW_TITLE,
     .grow = 1,
     .state = offsetof(iw3_ow_block, title),
     .buffer = offsetof(iw3_ow_block, title_buf),
     .capacity = sizeof(((iw3_ow_block*)0)->title_buf),
     .style = UI_TEXT_HEADING},
	{.kind = UI_BUTTON,
     .id = IW3_OW_CAPTION_CLOSE,
     .icon = IW3_ICON_CLOSE,
     .text = DD_STR("Close"),
     .width = 32,
     .height = 32,
     .style = UI_BUTTON_ICON,
     .flags = UI_NO_FOCUS | UI_BUTTON_ICON_ONLY,
     .state = offsetof(iw3_ow_block, caption_close)},
	{.kind = UI_ROW, .children = 2, .gap = 12},
	{.kind = UI_CANVAS, .id = IW3_OW_PREVIEWS, .width = 196, .height = 68, .state = offsetof(iw3_ow_block, previews)},
	{.kind = UI_LABEL,
     .id = IW3_OW_MESSAGE,
     .grow = 1,
     .state = offsetof(iw3_ow_block, message),
     .buffer = offsetof(iw3_ow_block, message_buf),
     .capacity = sizeof(((iw3_ow_block*)0)->message_buf),
     .flags = UI_WRAP},
	{.kind = UI_EDIT,
     .id = IW3_OW_EDIT,
     .text = DD_STR("Search apps and tools"),
     .state = offsetof(iw3_ow_block, edit),
     .buffer = offsetof(iw3_ow_block, edit_buf),
     .capacity = sizeof(((iw3_ow_block*)0)->edit_buf),
     .extra = offsetof(iw3_ow_block, edit_undo),
     .extra_capacity = sizeof(((iw3_ow_block*)0)->edit_undo),
     .style = UI_EDIT_SEARCH,
     .flags = UI_FOCUSABLE},
	{.kind = UI_LIST,
     .id = IW3_OW_LIST,
     .height = 300,
     .grow = 1,
     .state = offsetof(iw3_ow_block, list),
     .flags = UI_BORDER | UI_FOCUSABLE},
	{.kind = UI_LABEL,
     .id = IW3_OW_STATUS,
     .state = offsetof(iw3_ow_block, status),
     .buffer = offsetof(iw3_ow_block, status_buf),
     .capacity = sizeof(((iw3_ow_block*)0)->status_buf),
     .style = UI_TEXT_MUTED,
     .flags = UI_WRAP},
	{.kind = UI_SEPARATOR, .state = offsetof(iw3_ow_block, sep)},
	{.kind = UI_ROW, .children = 3, .gap = 8},
	{.kind = UI_SPACER, .grow = 1},
	{.kind = UI_BUTTON,
     .id = IW3_OW_ACCEPT,
     .min_width = 88,
     .state = offsetof(iw3_ow_block, accept),
     .buffer = offsetof(iw3_ow_block, accept_buf),
     .capacity = sizeof(((iw3_ow_block*)0)->accept_buf),
     .flags = UI_PRIMARY},
	{.kind = UI_BUTTON,
     .id = IW3_OW_CANCEL,
     .text = DD_STR("Cancel"),
     .min_width = 88,
     .state = offsetof(iw3_ow_block, cancel),
     .buffer = offsetof(iw3_ow_block, cancel_buf),
     .capacity = sizeof(((iw3_ow_block*)0)->cancel_buf),
     .flags = UI_CANCEL},
};

static const ui_view open_with_view = {
	.def = iw3_ow_def,
	.count = (uint32_t)(sizeof iw3_ow_def / sizeof iw3_ow_def[0]),
	.size = (uint32_t)sizeof(iw3_ow_block),
	.name = DD_STR("open_with_dialog"),
};

typedef struct iw3_ow_state
{
	iw3_ow_block block;
	bool open;
	size_t chosen; /* 1-based entry index, set only by explicit acceptance */
	iw3_open_with_test_fn* test_choice;
	void* test_ctx;
	iw3_array selected; /* dd_string (interned) */
	iw3_preview_strip previews;
	iw3_ow_entry entries[IW3_DLG_MAX_OW_ENTRIES];
	size_t entry_count;
	iw3_ow_row rows[IW3_DLG_MAX_OW_ENTRIES];
	size_t row_count;
} iw3_ow_state;

static iw3_ow_state ow_state;

typedef struct iw3_ow_ranked
{
	size_t index;
	int32_t score;
} iw3_ow_ranked;

static int32_t cmp_ow_ranked(void* ctx, const void* a, const void* b)
{
	(void)ctx;
	const iw3_ow_ranked* ra = (const iw3_ow_ranked*)a;
	const iw3_ow_ranked* rb = (const iw3_ow_ranked*)b;
	if (ra->score != rb->score)
	{
		return ra->score > rb->score ? -1 : 1;
	}
	return txt_icmp(ow_state.entries[ra->index].name, ow_state.entries[rb->index].name);
}

static void bind_ow_rows(size_t at)
{
	for (size_t i = 0; i < ow_state.row_count; ++i)
	{
		ow_state.rows[i].ui_state = i == at ? UI_ITEM_SELECTED : 0;
	}
	ow_state.block.list.items.focus = at < ow_state.row_count ? ow_state.rows[at].key : 0;
	ow_state.block.list.items.focus_at = at < ow_state.row_count ? (uint32_t)at : 0;
	ow_state.block.list.items.anchor = ow_state.block.list.items.focus;
	const ui_binding binding = {
		.fields = iw3_ow_fields,
		.field_count = (uint32_t)(sizeof iw3_ow_fields / sizeof iw3_ow_fields[0]),
		.records = ow_state.rows,
		.count = (uint32_t)ow_state.row_count,
		.stride = (uint32_t)sizeof ow_state.rows[0],
	};
	(void)ui_bind(&ow_state.block.view, IW3_OW_LIST, binding);
}

static void refresh_ow_results(void)
{
	if (!ow_state.open)
	{
		return;
	}
	const dd_string raw = iw3_text_of(dd_view_of(ow_state.block.edit_buf, sizeof ow_state.block.edit_buf));
	const dd_string trimmed = trim_ascii(raw);

	iw3_array ranked;
	iw3_array_init(&ranked, sizeof(iw3_ow_ranked));

	if (trimmed.len == 0)
	{
		for (size_t i = 0; i < ow_state.entry_count; i++)
		{
			iw3_ow_ranked* r = (iw3_ow_ranked*)iw3_array_push(&ranked);
			if (r != NULL)
			{
				r->index = i;
				r->score = ow_state.entries[i].uses * 100 + ow_state.entries[i].weight;
			}
		}
	}
	else
	{
		_Alignas(8) uint8_t q_buf[2048];
		txt_fuzzy_query query;
		const bool has_q = txt_fuzzy_prepare(trimmed, dd_slice_of(q_buf, sizeof q_buf), &query) == DD_OK;
		uint8_t scratch_buf[2048];
		dd_arena scratch;
		dd_arena_init(&scratch, dd_slice_of(scratch_buf, sizeof scratch_buf));

		for (size_t i = 0; i < ow_state.entry_count && has_q; i++)
		{
			const iw3_ow_entry* e = &ow_state.entries[i];
			bool all_matched = query.terms.len > 0;
			int32_t score = 0;
			for (size_t t = 0; t < query.terms.len; t++)
			{
				const txt_fuzzy_term* term = &query.terms.p[t];
				size_t sub = 0;
				if (txt_ifind(e->name, term->text, &sub))
				{
					score += sub == 0 ? TXT_FUZZY_LABEL_PREFIX_SCORE : TXT_FUZZY_LABEL_SCORE;
					continue;
				}
				if (txt_ifind(e->description, term->text, &sub))
				{
					score += 4096;
					continue;
				}
				if (txt_ifind(e->badge, term->text, &sub))
				{
					score += 1024;
					continue;
				}
				int32_t fscore = 0;
				if (txt_fuzzy_score(e->name, term, &scratch, &fscore, (dd_slice_u32){NULL, 0}, NULL) == DD_OK &&
				    fscore > 0)
				{
					score += fscore;
					continue;
				}
				all_matched = false;
				break;
			}
			if (all_matched && score > 0)
			{
				if (txt_icmp(e->name, trimmed) == 0)
				{
					score += (1 << 20);
				}
				else if (txt_fuzzy_starts_with_folded(e->name, trimmed))
				{
					score += (1 << 18);
				}
				iw3_ow_ranked* r = (iw3_ow_ranked*)iw3_array_push(&ranked);
				if (r != NULL)
				{
					r->index = i;
					r->score = score + e->uses * 40 + e->weight;
				}
			}
		}
		dd_arena_free(&scratch);
	}

	(void)iw3_array_sort(&ranked, cmp_ow_ranked, NULL);
	ow_state.row_count = ranked.count;
	const iw3_ow_ranked* r = (const iw3_ow_ranked*)ranked.p;
	for (size_t i = 0; i < ranked.count; i++)
	{
		const iw3_ow_entry* e = &ow_state.entries[r[i].index];
		ow_state.rows[i].key = (uint64_t)(i + 1);
		ow_state.rows[i].icon = e->icon;
		ow_state.rows[i].name = e->name;
		ow_state.rows[i].description = e->description;
		ow_state.rows[i].badge = e->badge;
		ow_state.rows[i].entry_index = r[i].index;
	}
	iw3_array_free(&ranked);
	bind_ow_rows(0);

	if (ow_state.row_count == 0)
	{
		iw3_text_copy(dd_slice_of(ow_state.block.status_buf, sizeof ow_state.block.status_buf),
		              iw3_cs("No matching apps or tools."));
		ui_show(&ow_state.block.view, IW3_OW_STATUS, true);
		ui_update(&ow_state.block.view, IW3_OW_STATUS);
	}
	else
	{
		ui_show(&ow_state.block.view, IW3_OW_STATUS, false);
	}
}

static bool launch_ow_tool(const iw3_installed_tool* tool, dd_view_string selected)
{
	if (selected.len == 0)
	{
		return false;
	}
	const iw3_file_attributes attr = iw3_read_attributes(tool->executable);
	if (!is_absolute_path_str(tool->executable) || !attr.known)
	{
		return false;
	}
	sys_file_info exe_info;
	if (sys_path_info(tool->executable, &exe_info, NULL) != DD_OK || exe_info.kind != SYS_KIND_FILE)
	{
		return false;
	}
	const dd_view_string items = iw3_tools_accepts_multiple_items(tool) ? selected : (dd_view_string){selected.p, 1};
	for (size_t i = 0; i < items.len; i++)
	{
		if (!dlg_file_exists(items.p[i]))
		{
			return false;
		}
	}
	iw3_array args;
	iw3_array_init(&args, sizeof(dd_string));
	if (iw3_tools_build_arguments(tool, items, &args) != DD_OK)
	{
		iw3_array_free(&args);
		return false;
	}
	uint8_t scratch_buf[8192];
	dd_arena scratch;
	dd_arena_init(&scratch, dd_slice_of(scratch_buf, sizeof scratch_buf));
	const dd_view_string arg_view = {(const dd_string*)args.p, args.count};
	const dd_status st = sys_launch(tool->executable, arg_view, iw3_cs(""), &scratch, NULL);
	dd_arena_free(&scratch);
	iw3_array_free(&args);
	return st == DD_OK;
}

static bool invoke_ow_entry(const iw3_ow_entry* e, dd_view_string selected)
{
	switch (e->action)
	{
	case IW3_OW_ACT_TOOL: return launch_ow_tool(&e->tool, selected);
	case IW3_OW_ACT_EDIT: iw3_frame_open_edit_task(); return true;
	case IW3_OW_ACT_CONVERT: iw3_frame_open_convert_task(); return true;
	case IW3_OW_ACT_RENAME: iw3_frame_open_rename_task(); return true;
	case IW3_OW_ACT_COPY: iw3_frame_copy_or_move_to_folder(false); return true;
	case IW3_OW_ACT_MOVE: iw3_frame_copy_or_move_to_folder(true); return true;
	case IW3_OW_ACT_ROTATE_LEFT:
		if (selected.len > 0)
		{
			iw3_frame_rotate_photo(selected.p[0], false);
			return true;
		}
		return false;
	case IW3_OW_ACT_ROTATE_RIGHT:
		if (selected.len > 0)
		{
			iw3_frame_rotate_photo(selected.p[0], true);
			return true;
		}
		return false;
	case IW3_OW_ACT_SHOW_IN_FOLDER: iw3_frame_show_in_file_browser(); return true;
	}
	return false;
}

static void accept_ow(ui_view* view, uint64_t row)
{
	if (!ow_state.open || ow_state.chosen != 0)
	{
		return;
	}
	if (row == 0)
	{
		row = ow_state.block.list.items.focus;
	}
	if (row != 0 && row <= ow_state.row_count)
	{
		ow_state.chosen = ow_state.rows[row - 1].entry_index + 1u;
		ui_view_close(view);
	}
}

static uint32_t ow_dialog_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply)
{
	(void)app;
	(void)reply;

	switch (e->type)
	{
	case UI_EV_PAINT:
		if (e->id == IW3_OW_PREVIEWS)
		{
			paint_preview_strip(&e->in.paint, &ow_state.previews, ow_state.selected.count);
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_EV_CHANGE:
		if (e->id == IW3_OW_EDIT)
		{
			refresh_ow_results();
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_EV_OPEN:
		if (e->id == IW3_OW_LIST && e->item > 0 && e->via != UI_VIA_NONE)
		{
			accept_ow(view, e->item);
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_EV_COMMIT:
		/* Focus loss commits the edit too, but only Enter accepts the dialog. */
		if (e->id == IW3_OW_EDIT && e->via == UI_VIA_KEY)
		{
			accept_ow(view, 0);
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_EV_PRESS:
		if (e->id == IW3_OW_ACCEPT && e->via != UI_VIA_NONE)
		{
			accept_ow(view, 0);
			return UI_DONE;
		}
		if (e->id == IW3_OW_CANCEL || e->id == IW3_OW_CAPTION_CLOSE)
		{
			ui_view_close(view);
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_EV_KEY:
		if (e->id == IW3_OW_EDIT && ow_state.row_count != 0)
		{
			const int32_t step = chooser_key_step(e);
			if (step != 0)
			{
				const size_t at = chooser_step_row(ow_state.block.list.items.focus, ow_state.row_count, step);
				bind_ow_rows(at);
				ui_reveal(view, IW3_OW_LIST, ow_state.rows[at].key);
				return UI_DONE;
			}
		}
		return UI_DEFAULT;

	case UI_EV_CANCEL: ui_view_close(view); return UI_DONE;

	case UI_EV_CLOSED:
	{
		const bool accepted = ow_state.chosen != 0 && ow_state.chosen <= ow_state.entry_count;
		const iw3_ow_entry chosen = accepted ? ow_state.entries[ow_state.chosen - 1] : (iw3_ow_entry){0};
		iw3_open_with_test_fn* const test_choice = ow_state.test_choice;
		void* const test_ctx = ow_state.test_ctx;

		ui_unbind(&ow_state.block.view, IW3_OW_LIST);
		iw3_dialog_untrack(view);
		iw3_preview_strip_clear(&ow_state.previews);

		iw3_array selected = ow_state.selected;
		ow_state.selected = (iw3_array){0};
		ow_state.open = false;
		ow_state.chosen = 0;
		ow_state.row_count = 0;

		if (accepted)
		{
			const dd_view_string sel_view = {(const dd_string*)selected.p, selected.count};
			if (test_choice != NULL)
			{
				test_choice(test_ctx, chosen.name, sel_view);
			}
			else if (invoke_ow_entry(&chosen, sel_view))
			{
				iw3_open_with_record_use(iw3_cs(chosen.key));
			}
			else
			{
				iw3_frame_show_error(iw3_cs("Open with"), iw3_cs("Failed to open selected items"));
			}
		}
		iw3_array_free(&selected);
		return UI_DONE;
	}

	default: return UI_DEFAULT;
	}
}

static void append_ow_internal(dd_string name, dd_string desc, uint32_t icon, dd_string identity, iw3_ow_action action)
{
	if (ow_state.entry_count >= IW3_DLG_MAX_OW_ENTRIES)
	{
		return;
	}
	iw3_ow_entry* e = &ow_state.entries[ow_state.entry_count++];
	memset(e, 0, sizeof *e);
	e->name = name;
	e->description = desc;
	e->badge = iw3_cs("Tool");
	e->icon = icon;
	(void)iw3_open_with_key(identity, dd_slice_of(e->key, sizeof e->key));
	e->action = action;
	e->weight = 10;
	e->uses = iw3_open_with_uses(iw3_cs(e->key));
}

static dd_status show_open_with(ui_window* w)
{
	ow_state.block.view = open_with_view;
	const ui_dialog_desc desc = {.title = DD_STR("Open with"),
	                             .size = {600.0f, 540.0f},
	                             .flags = UI_DIALOG_MODAL | UI_DIALOG_DRAWN_CAPTION};
	iw3_text_copy(dd_slice_of(ow_state.block.title_buf, sizeof ow_state.block.title_buf), desc.title);
	const dd_status result = ui_dialog_show(w, &ow_state.block.view, ow_dialog_fn, NULL, &desc);
	if (result != DD_OK)
	{
		return result;
	}
	ow_state.open = true;
	iw3_dialog_track(&ow_state.block.view, false);
	iw3_preview_strip_publish(&ow_state.previews, pf_textures());
	ui_show(&ow_state.block.view, IW3_OW_PREVIEWS, ow_state.previews.count > 0);
	refresh_ow_results();
	(void)ui_focus(&ow_state.block.view, IW3_OW_EDIT);
	ui_update_view(&ow_state.block.view);
	return DD_OK;
}

void iw3_dialog_open_with_chooser(dd_view_string selected, dd_string focused)
{
	ui_window* const w = iw3_frame_window();
	if (w == NULL || selected.len == 0)
	{
		return;
	}
	if (ow_state.open)
	{
		ui_view_close(&ow_state.block.view);
	}

	memset(&ow_state, 0, sizeof ow_state);
	iw3_array_init(&ow_state.selected, sizeof(dd_string));
	for (size_t i = 0; i < selected.len; i++)
	{
		dd_string* s = (dd_string*)iw3_array_push(&ow_state.selected);
		if (s != NULL)
		{
			*s = iw3_intern(selected.p[i]);
		}
	}
	/* Rotate focused item to front */
	if (focused.len > 0 && ow_state.selected.count > 1)
	{
		dd_string* p = (dd_string*)ow_state.selected.p;
		for (size_t i = 1; i < ow_state.selected.count; i++)
		{
			if (iw3_path_equal(p[i], focused))
			{
				const dd_string tmp = p[i];
				for (size_t j = i; j > 0; j--)
				{
					p[j] = p[j - 1];
				}
				p[0] = tmp;
				break;
			}
		}
	}

	const dd_view_string sel_view = {(const dd_string*)ow_state.selected.p, ow_state.selected.count};
	load_preview_thumbnails(sel_view, ow_state.previews.images, &ow_state.previews.count);

	/* Configured tools */
	iw3_app_state* const app = iw3_app_state_get();
	iw3_array targets;
	iw3_array_init(&targets, sizeof(iw3_tool_target));
	for (size_t i = 0; i < sel_view.len; i++)
	{
		iw3_tool_target* t = (iw3_tool_target*)iw3_array_push(&targets);
		if (t != NULL)
		{
			t->path = sel_view.p[i];
			t->kind = (iw3_item_kind)iw3_classify(sel_view.p[i], false);
		}
	}
	iw3_array tool_ptrs;
	iw3_array_init(&tool_ptrs, sizeof(const iw3_installed_tool*));
	(void)iw3_tools_for_targets(&app->tools.installed,
	                            (iw3_tool_target_view){(const iw3_tool_target*)targets.p, targets.count}, &tool_ptrs);

	const iw3_installed_tool* const* tlist = (const iw3_installed_tool* const*)tool_ptrs.p;
	for (size_t i = 0; i < tool_ptrs.count && ow_state.entry_count < IW3_DLG_MAX_OW_ENTRIES; i++)
	{
		const iw3_installed_tool* tl = tlist[i];
		iw3_ow_entry* e = &ow_state.entries[ow_state.entry_count++];
		memset(e, 0, sizeof *e);
		e->name = tl->name;
		e->description = (sel_view.len > 1 && !iw3_tools_accepts_multiple_items(tl))
		                     ? iw3_cs("First item only")
		                     : sys_path_file_name(tl->executable);
		e->badge = iw3_cs("Tool");
		e->icon = IW3_ICON_TOOLS;
		char id_buf[IW3_PATH_CAP];
		snprintf(id_buf, sizeof id_buf, "configured:%.*s|%.*s", (int)tl->executable.len, (const char*)tl->executable.p,
		         (int)tl->invoke.len, (const char*)tl->invoke.p);
		(void)iw3_open_with_key(iw3_cs(id_buf), dd_slice_of(e->key, sizeof e->key));
		e->action = IW3_OW_ACT_TOOL;
		e->tool = *tl;
		e->weight = 15;
		e->uses = iw3_open_with_uses(iw3_cs(e->key));
	}
	iw3_array_free(&tool_ptrs);
	iw3_array_free(&targets);

	/* Internal commands */
	bool writable = true;
	for (size_t i = 0; i < sel_view.len; i++)
	{
		iw3_file_snapshot snap;
		if (!iw3_snapshot_file(sel_view.p[i], &snap) || !snap.exists || snap.read_only)
		{
			writable = false;
			break;
		}
	}
	const bool single_photo = writable && sel_view.len == 1 && iw3_is_editable_image(sel_view.p[0]);
	const iw3_item_kind first_kind = iw3_classify(sel_view.p[0], false);
	const bool single_media = writable && sel_view.len == 1 && !iw3_retro_is_rendered(sel_view.p[0]) &&
	                          (first_kind == IW3_ITEM_VIDEO || first_kind == IW3_ITEM_AUDIO);
	if (single_photo)
	{
		append_ow_internal(iw3_cs("Photo Edit"), iw3_cs("Crop, straighten, colour, exposure"), IW3_ICON_EDIT,
		                   iw3_cs("internal:edit"), IW3_OW_ACT_EDIT);
	}
	else if (single_media)
	{
		append_ow_internal(iw3_cs("Media Edit"), iw3_cs("Trim, rotate or repair media"), IW3_ICON_TRIM,
		                   iw3_cs("internal:edit"), IW3_OW_ACT_EDIT);
	}

	bool all_images = true;
	for (size_t i = 0; i < sel_view.len; i++)
	{
		if (!iw3_is_supported_image(sel_view.p[i]))
		{
			all_images = false;
			break;
		}
	}
	if (all_images)
	{
		append_ow_internal(iw3_cs("Convert or Resize"), iw3_cs("JPEG, PNG, WebP, JPEG XL, AVIF"), IW3_ICON_CONVERT,
		                   iw3_cs("internal:convert"), IW3_OW_ACT_CONVERT);
	}
	if (writable)
	{
		append_ow_internal(iw3_cs("Batch Rename"), iw3_cs("Rename selected items with a pattern"), IW3_ICON_RENAME,
		                   iw3_cs("internal:rename"), IW3_OW_ACT_RENAME);
	}
	append_ow_internal(iw3_cs("Copy to folder"), iw3_cs("Copy selected items to another folder"),
	                   IW3_ICON_COPY_TO_FOLDER, iw3_cs("internal:copy"), IW3_OW_ACT_COPY);
	if (writable)
	{
		append_ow_internal(iw3_cs("Move to folder"), iw3_cs("Move selected items to another folder"),
		                   IW3_ICON_MOVE_TO_FOLDER, iw3_cs("internal:move"), IW3_OW_ACT_MOVE);
	}
	if (single_photo)
	{
		append_ow_internal(iw3_cs("Rotate left"), iw3_cs("Rotate 90 degrees counter-clockwise"),
		                   IW3_ICON_ROTATE_ANTICLOCKWISE, iw3_cs("internal:rotate_left"), IW3_OW_ACT_ROTATE_LEFT);
		append_ow_internal(iw3_cs("Rotate right"), iw3_cs("Rotate 90 degrees clockwise"), IW3_ICON_ROTATE_CLOCKWISE,
		                   iw3_cs("internal:rotate_right"), IW3_OW_ACT_ROTATE_RIGHT);
	}
	if (sel_view.len == 1)
	{
		append_ow_internal(iw3_cs("Show in file browser"), iw3_cs("Reveal selected file in its folder"),
		                   IW3_ICON_OPEN_FOLDER, iw3_cs("internal:show_in_folder"), IW3_OW_ACT_SHOW_IN_FOLDER);
	}

	const dd_string first_name = sys_path_file_name(sel_view.p[0]);
	if (sel_view.len == 1)
	{
		iw3_text_copy(dd_slice_of(ow_state.block.message_buf, sizeof ow_state.block.message_buf), first_name);
	}
	else
	{
		snprintf(ow_state.block.message_buf, sizeof ow_state.block.message_buf, "%zu items selected", sel_view.len);
	}
	iw3_text_copy(dd_slice_of(ow_state.block.accept_buf, sizeof ow_state.block.accept_buf), iw3_cs("Open"));
	iw3_text_copy(dd_slice_of(ow_state.block.cancel_buf, sizeof ow_state.block.cancel_buf), iw3_cs("Cancel"));

	if (show_open_with(w) != DD_OK)
	{
		iw3_preview_strip_clear(&ow_state.previews);
		iw3_array_free(&ow_state.selected);
	}
}

/* ---- 3. Rename dialog ---------------------------------------------------------------------------------------- */

enum
{
	IW3_RN_ICON = 1,
	IW3_RN_TITLE,
	IW3_RN_MESSAGE,
	IW3_RN_PREVIEWS,
	IW3_RN_EDIT,
	IW3_RN_ERROR,
	IW3_RN_ACCEPT,
	IW3_RN_CANCEL,
	IW3_RN_CAPTION_CLOSE
};

typedef struct iw3_rename_block
{
	ui_view view;
	ui_box_state caption;
	ui_button_state caption_close;
	ui_icon_state icon;
	ui_label_state title;
	char title_buf[64];
	ui_label_state message;
	char message_buf[IW3_LINE_CAP];
	ui_canvas_state previews;
	ui_edit_state edit;
	char edit_buf[IW3_NAME_CAP];
	char edit_undo[IW3_NAME_CAP];
	ui_label_state error;
	char error_buf[IW3_LINE_CAP];
	ui_button_state accept;
	char accept_buf[64];
	ui_button_state cancel;
	char cancel_buf[64];
} iw3_rename_block;

static const ui_def iw3_rename_def[] = {
	{.kind = UI_COLUMN, .children = 6, .pad = 16, .gap = IW3_GAP_GROUP},
	{.kind = UI_ROW, .children = 2, .gap = 10, .flags = UI_CAPTION, .state = offsetof(iw3_rename_block, caption)},
	{.kind = UI_LABEL,
     .id = IW3_RN_TITLE,
     .grow = 1,
     .state = offsetof(iw3_rename_block, title),
     .buffer = offsetof(iw3_rename_block, title_buf),
     .capacity = sizeof(((iw3_rename_block*)0)->title_buf),
     .style = UI_TEXT_HEADING,
     .flags = UI_WRAP},
	{.kind = UI_BUTTON,
     .id = IW3_RN_CAPTION_CLOSE,
     .icon = IW3_ICON_CLOSE,
     .text = DD_STR("Close"),
     .width = 32,
     .height = 32,
     .style = UI_BUTTON_ICON,
     .flags = UI_NO_FOCUS | UI_BUTTON_ICON_ONLY,
     .state = offsetof(iw3_rename_block, caption_close)},
	{.kind = UI_ROW, .children = 2, .gap = 8, .align = UI_ALIGN_CENTRE},
	{.kind = UI_ICON, .id = IW3_RN_ICON, .width = 24, .height = 24, .state = offsetof(iw3_rename_block, icon)},
	{.kind = UI_LABEL,
     .id = IW3_RN_MESSAGE,
     .grow = 1,
     .state = offsetof(iw3_rename_block, message),
     .buffer = offsetof(iw3_rename_block, message_buf),
     .capacity = sizeof(((iw3_rename_block*)0)->message_buf),
     .flags = UI_WRAP},
	{.kind = UI_CANVAS, .id = IW3_RN_PREVIEWS, .height = 68, .state = offsetof(iw3_rename_block, previews)},
	{.kind = UI_EDIT,
     .id = IW3_RN_EDIT,
     .text = DD_STR("New name"),
     .state = offsetof(iw3_rename_block, edit),
     .buffer = offsetof(iw3_rename_block, edit_buf),
     .capacity = sizeof(((iw3_rename_block*)0)->edit_buf),
     .extra = offsetof(iw3_rename_block, edit_undo),
     .extra_capacity = sizeof(((iw3_rename_block*)0)->edit_undo),
     .flags = UI_FOCUSABLE},
	{.kind = UI_LABEL,
     .id = IW3_RN_ERROR,
     .state = offsetof(iw3_rename_block, error),
     .buffer = offsetof(iw3_rename_block, error_buf),
     .capacity = sizeof(((iw3_rename_block*)0)->error_buf),
     .style = UI_TEXT_MUTED,
     .flags = UI_WRAP},
	{.kind = UI_ROW, .children = 2, .gap = 8, .align = UI_JUSTIFY_CENTRE},
	{.kind = UI_BUTTON,
     .id = IW3_RN_ACCEPT,
     .min_width = 88,
     .state = offsetof(iw3_rename_block, accept),
     .buffer = offsetof(iw3_rename_block, accept_buf),
     .capacity = sizeof(((iw3_rename_block*)0)->accept_buf),
     .flags = UI_PRIMARY},
	{.kind = UI_BUTTON,
     .id = IW3_RN_CANCEL,
     .min_width = 88,
     .state = offsetof(iw3_rename_block, cancel),
     .buffer = offsetof(iw3_rename_block, cancel_buf),
     .capacity = sizeof(((iw3_rename_block*)0)->cancel_buf),
     .flags = UI_CANCEL},
};

static const ui_view rename_view = {
	.def = iw3_rename_def,
	.count = (uint32_t)(sizeof iw3_rename_def / sizeof iw3_rename_def[0]),
	.size = (uint32_t)sizeof(iw3_rename_block),
	.name = DD_STR("rename_dialog"),
};

typedef struct iw3_rename_state
{
	iw3_rename_block block;
	bool open;
	bool accepted;
	iw3_rename_pick_fn* fn;
	void* ctx;
	iw3_preview_strip previews;
} iw3_rename_state;

static iw3_rename_state rn_state;

static bool validate_rename_input(void)
{
	const dd_string raw = iw3_text_of(dd_view_of(rn_state.block.edit_buf, sizeof rn_state.block.edit_buf));
	const iw3_name_problem prob = iw3_validate_file_name(raw);
	if (prob != IW3_NAME_OK)
	{
		iw3_text_copy(dd_slice_of(rn_state.block.error_buf, sizeof rn_state.block.error_buf),
		              iw3_cs("Enter a file name without a folder path."));
		ui_show(&rn_state.block.view, IW3_RN_ERROR, true);
		ui_update(&rn_state.block.view, IW3_RN_ERROR);
		return false;
	}
	return true;
}

static uint32_t rename_dialog_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply)
{
	(void)app;
	(void)reply;

	switch (e->type)
	{
	case UI_EV_PAINT:
		if (e->id == IW3_RN_PREVIEWS)
		{
			paint_preview_strip(&e->in.paint, &rn_state.previews, 1);
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_EV_PRESS:
		if (e->id == IW3_RN_ACCEPT)
		{
			if (validate_rename_input())
			{
				rn_state.accepted = true;
				ui_view_close(view);
			}
			return UI_DONE;
		}
		if (e->id == IW3_RN_CANCEL || e->id == IW3_RN_CAPTION_CLOSE)
		{
			rn_state.accepted = false;
			ui_view_close(view);
			return UI_DONE;
		}
		return UI_DEFAULT;

	case UI_EV_KEY:
		if (e->in.input.kind == UI_IN_KEY_DOWN)
		{
			if (e->in.input.key == UI_KEY_ENTER)
			{
				if (validate_rename_input())
				{
					rn_state.accepted = true;
					ui_view_close(view);
				}
				return UI_DONE;
			}
			if (e->in.input.key == UI_KEY_ESCAPE)
			{
				rn_state.accepted = false;
				ui_view_close(view);
				return UI_DONE;
			}
		}
		return UI_DEFAULT;

	case UI_EV_CLOSED:
	{
		iw3_rename_pick_fn* const fn = rn_state.fn;
		void* const ctx = rn_state.ctx;
		const bool accepted = rn_state.accepted;
		char name_buf[IW3_NAME_CAP];
		const dd_string new_name = accepted ? iw3_text_copy(dd_slice_of(name_buf, sizeof name_buf),
		                                                    iw3_text_of(dd_view_of(rn_state.block.edit_buf,
		                                                                           sizeof rn_state.block.edit_buf)))
		                                    : iw3_cs("");

		iw3_dialog_untrack(view);
		iw3_preview_strip_clear(&rn_state.previews);
		rn_state.open = false;
		rn_state.fn = NULL;
		rn_state.ctx = NULL;
		if (fn != NULL)
		{
			fn(ctx, accepted, new_name);
		}
		return UI_DONE;
	}

	default: return UI_DEFAULT;
	}
}

void iw3_dialog_rename(dd_string path, iw3_rename_pick_fn* fn, void* ctx)
{
	ui_window* const w = iw3_frame_window();
	if (w == NULL || path.len == 0)
	{
		if (fn != NULL)
		{
			fn(ctx, false, iw3_cs(""));
		}
		return;
	}
	if (rn_state.open)
	{
		ui_view_close(&rn_state.block.view);
	}

	memset(&rn_state, 0, sizeof rn_state);
	rn_state.fn = fn;
	rn_state.ctx = ctx;

	const dd_view_string one = {&path, 1};
	load_preview_thumbnails(one, rn_state.previews.images, &rn_state.previews.count);

	rn_state.block.view = rename_view;

	rn_state.block.icon.icon = IW3_ICON_RENAME;
	iw3_text_copy(dd_slice_of(rn_state.block.title_buf, sizeof rn_state.block.title_buf), iw3_cs("Rename"));
	const dd_string fname = sys_path_file_name(path);
	snprintf(rn_state.block.message_buf, sizeof rn_state.block.message_buf, "Enter a new name for %.*s.",
	         (int)fname.len, (const char*)fname.p);
	iw3_text_copy(dd_slice_of(rn_state.block.edit_buf, sizeof rn_state.block.edit_buf), fname);
	rn_state.block.edit.line.len = (uint32_t)strlen(rn_state.block.edit_buf);
	const dd_string stem = iw3_path_stem(fname);
	rn_state.block.edit.line.anchor = 0;
	rn_state.block.edit.line.caret = (uint32_t)stem.len;

	iw3_text_copy(dd_slice_of(rn_state.block.accept_buf, sizeof rn_state.block.accept_buf), iw3_cs("Rename"));
	iw3_text_copy(dd_slice_of(rn_state.block.cancel_buf, sizeof rn_state.block.cancel_buf), iw3_cs("Cancel"));

	const ui_dialog_desc desc = {
		.title = iw3_cs("Rename"),
		.size = {440.0f, 0.0f},
		.flags = UI_DIALOG_MODAL | UI_DIALOG_DRAWN_CAPTION,
	};

	if (ui_dialog_show(w, &rn_state.block.view, rename_dialog_fn, NULL, &desc) != DD_OK)
	{
		iw3_preview_strip_clear(&rn_state.previews);
		if (fn != NULL)
		{
			fn(ctx, false, iw3_cs(""));
		}
		return;
	}

	rn_state.open = true;
	iw3_dialog_track(&rn_state.block.view, false);
	iw3_preview_strip_publish(&rn_state.previews, pf_textures());
	ui_show(&rn_state.block.view, IW3_RN_PREVIEWS, rn_state.previews.count > 0);
	ui_show(&rn_state.block.view, IW3_RN_ERROR, false);
	ui_focus(&rn_state.block.view, IW3_RN_EDIT);
	ui_update_view(&rn_state.block.view);
}

/* ---- 4. Delete confirmation dialog --------------------------------------------------------------------------- */

void iw3_dialog_delete_confirm(dd_view_string paths, iw3_dialog_fn* fn, void* ctx)
{
	if (paths.len == 0)
	{
		if (fn != NULL)
		{
			fn(ctx, IW3_DIALOG_CANCEL);
		}
		return;
	}
	iw3_preview_strip previews = {0};
	load_preview_thumbnails(paths, previews.images, &previews.count);

	const dd_string trash = sys_trash_name();
	char msg_buf[IW3_MESSAGE_CAP];
	if (paths.len == 1)
	{
		const dd_string fname = sys_path_file_name(paths.p[0]);
		snprintf(msg_buf, sizeof msg_buf,
		         "Move %.*s to the %.*s?\n\nImageWalker will not permanently delete items that cannot be recycled.",
		         (int)fname.len, (const char*)fname.p, (int)trash.len, (const char*)trash.p);
	}
	else
	{
		snprintf(msg_buf, sizeof msg_buf,
		         "Move %zu selected items to the %.*s?\n\nImageWalker will not permanently delete items that cannot be "
		         "recycled.",
		         paths.len, (int)trash.len, (const char*)trash.p);
	}

	char ok_buf[128];
	snprintf(ok_buf, sizeof ok_buf, "Move to %.*s", (int)trash.len, (const char*)trash.p);

	const iw3_dialog_spec spec = {
		.title = trash,
		.icon = IW3_ICON_DEL,
		.text = iw3_cs(msg_buf),
		.buttons = {IW3_DIALOG_OK, IW3_DIALOG_CANCEL, 0, 0},
		.button_text = {iw3_cs(ok_buf), iw3_cs("Cancel")},
		.default_button = IW3_DIALOG_OK,
		.width = 460.0f,
	};

	const iw3_dialog_extra_row extra = {
		.kind = IW3_DIALOG_EXTRA_THUMBNAILS,
		.data.thumbnails = {.images = previews.images, .image_count = previews.count, .total_count = paths.len},
	};
	const dd_status status = iw3_dialog_show_ex(iw3_frame_window(), &spec,
	                                            (iw3_dialog_extra_list){&extra, previews.count > 0 ? 1u : 0u},
	                                            pf_textures(), fn, ctx);
	iw3_preview_strip_clear(&previews);
	if (status != DD_OK)
	{
		iw3_log_once(iw3_cs("Delete confirmation"), dd_status_name(status));
		if (fn != NULL)
		{
			fn(ctx, IW3_DIALOG_CANCEL);
		}
	}
}

/* ---- 5. Transfer report dialog ------------------------------------------------------------------------------- */

enum
{
	IW3_TR_TITLE = 1,
	IW3_TR_SUMMARY,
	IW3_TR_LIST,
	IW3_TR_CLOSE,
	IW3_TR_CAPTION_CLOSE
};

typedef struct iw3_tr_row
{
	uint64_t key;
	dd_string text;
	uint8_t ui_state;
	uint8_t reserved[7];
} iw3_tr_row;

static const ui_field iw3_tr_fields[] = {
	{.use = UI_USE_KEY, .type = UI_TYPE_U64, .at = offsetof(iw3_tr_row, key)},
	{.use = UI_USE_TITLE, .type = UI_TYPE_STRING, .at = offsetof(iw3_tr_row, text)},
	{.use = UI_USE_STATE, .type = UI_TYPE_U8, .at = offsetof(iw3_tr_row, ui_state)},
};

typedef struct iw3_tr_block
{
	ui_view view;
	ui_box_state caption;
	ui_button_state caption_close;
	ui_label_state title;
	char title_buf[IW3_LINE_CAP];
	ui_label_state summary;
	char summary_buf[IW3_LINE_CAP];
	ui_list_state list;
	ui_button_state close_btn;
	char close_buf[64];
} iw3_tr_block;

static const ui_def iw3_tr_def[] = {
	{.kind = UI_COLUMN, .children = 4, .pad = 16, .gap = IW3_GAP_GROUP},
	{.kind = UI_ROW, .children = 2, .gap = 10, .flags = UI_CAPTION, .state = offsetof(iw3_tr_block, caption)},
	{.kind = UI_LABEL,
     .id = IW3_TR_TITLE,
     .grow = 1,
     .state = offsetof(iw3_tr_block, title),
     .buffer = offsetof(iw3_tr_block, title_buf),
     .capacity = sizeof(((iw3_tr_block*)0)->title_buf),
     .style = UI_TEXT_HEADING,
     .flags = UI_WRAP},
	{.kind = UI_BUTTON,
     .id = IW3_TR_CAPTION_CLOSE,
     .icon = IW3_ICON_CLOSE,
     .text = DD_STR("Close"),
     .width = 32,
     .height = 32,
     .style = UI_BUTTON_ICON,
     .flags = UI_NO_FOCUS | UI_BUTTON_ICON_ONLY,
     .state = offsetof(iw3_tr_block, caption_close)},
	{.kind = UI_LABEL,
     .id = IW3_TR_SUMMARY,
     .state = offsetof(iw3_tr_block, summary),
     .buffer = offsetof(iw3_tr_block, summary_buf),
     .capacity = sizeof(((iw3_tr_block*)0)->summary_buf),
     .flags = UI_WRAP},
	{.kind = UI_LIST,
     .id = IW3_TR_LIST,
     .height = 240,
     .grow = 1,
     .state = offsetof(iw3_tr_block, list),
     .flags = UI_BORDER | UI_FOCUSABLE},
	{.kind = UI_ROW, .children = 1, .align = UI_JUSTIFY_CENTRE},
	{.kind = UI_BUTTON,
     .id = IW3_TR_CLOSE,
     .min_width = 88,
     .state = offsetof(iw3_tr_block, close_btn),
     .buffer = offsetof(iw3_tr_block, close_buf),
     .capacity = sizeof(((iw3_tr_block*)0)->close_buf),
     .flags = UI_PRIMARY | UI_CANCEL},
};

static const ui_view transfer_report_view = {
	.def = iw3_tr_def,
	.count = (uint32_t)(sizeof iw3_tr_def / sizeof iw3_tr_def[0]),
	.size = (uint32_t)sizeof(iw3_tr_block),
	.name = DD_STR("transfer_report_dialog"),
};

typedef struct iw3_tr_state
{
	iw3_tr_block block;
	bool open;
	bool has_report;
	char title[IW3_LINE_CAP];
	char summary[IW3_LINE_CAP];
	iw3_tr_row rows[IW3_DLG_MAX_REPORT_ROWS];
	size_t row_count;
} iw3_tr_state;

static iw3_tr_state tr_state;

static uint32_t tr_dialog_fn(void* app, ui_view* view, const ui_event* e, ui_reply* reply)
{
	(void)app;
	(void)reply;
	switch (e->type)
	{
	case UI_EV_PRESS:
		if (e->id == IW3_TR_CLOSE || e->id == IW3_TR_CAPTION_CLOSE)
		{
			ui_view_close(view);
			return UI_DONE;
		}
		return UI_DEFAULT;
	case UI_EV_KEY:
		if (e->in.input.kind == UI_IN_KEY_DOWN && (e->in.input.key == UI_KEY_ENTER || e->in.input.key == UI_KEY_ESCAPE))
		{
			ui_view_close(view);
			return UI_DONE;
		}
		return UI_DEFAULT;
	case UI_EV_CLOSED:
		ui_unbind(&tr_state.block.view, IW3_TR_LIST);
		iw3_dialog_untrack(view);
		tr_state.open = false;
		return UI_DONE;
	default: return UI_DEFAULT;
	}
}

void iw3_dialog_record_transfer_report(dd_string title, dd_string summary, dd_view_string results)
{
	tr_state.has_report = true;
	snprintf(tr_state.title, sizeof tr_state.title, "%.*s results", (int)title.len, (const char*)title.p);
	iw3_text_copy(dd_slice_of(tr_state.summary, sizeof tr_state.summary), summary);
	tr_state.row_count = results.len > IW3_DLG_MAX_REPORT_ROWS ? IW3_DLG_MAX_REPORT_ROWS : results.len;
	for (size_t i = 0; i < tr_state.row_count; i++)
	{
		tr_state.rows[i].key = (uint64_t)(i + 1);
		tr_state.rows[i].text = iw3_intern(results.p[i]);
		tr_state.rows[i].ui_state = 0;
	}
}

bool iw3_dialog_has_transfer_report(void)
{
	return tr_state.has_report && iw3_frame_is_open();
}

void iw3_dialog_show_transfer_report(void)
{
	ui_window* const w = iw3_frame_window();
	if (!tr_state.has_report || w == NULL)
	{
		return;
	}
	if (tr_state.open)
	{
		ui_view_close(&tr_state.block.view);
	}

	memset(&tr_state.block, 0, sizeof tr_state.block);
	tr_state.block.view = transfer_report_view;

	iw3_text_copy(dd_slice_of(tr_state.block.title_buf, sizeof tr_state.block.title_buf), iw3_cs(tr_state.title));
	iw3_text_copy(dd_slice_of(tr_state.block.summary_buf, sizeof tr_state.block.summary_buf), iw3_cs(tr_state.summary));
	iw3_text_copy(dd_slice_of(tr_state.block.close_buf, sizeof tr_state.block.close_buf), iw3_cs("Close"));

	const ui_dialog_desc desc = {
		.title = iw3_cs(tr_state.title),
		.size = {560.0f, 0.0f},
		.flags = UI_DIALOG_MODAL | UI_DIALOG_DRAWN_CAPTION,
	};
	if (ui_dialog_show(w, &tr_state.block.view, tr_dialog_fn, NULL, &desc) != DD_OK)
	{
		return;
	}
	tr_state.open = true;
	iw3_dialog_track(&tr_state.block.view, false);

	const ui_binding binding = {
		.fields = iw3_tr_fields,
		.field_count = (uint32_t)(sizeof iw3_tr_fields / sizeof iw3_tr_fields[0]),
		.records = tr_state.rows,
		.count = (uint32_t)tr_state.row_count,
		.stride = (uint32_t)sizeof tr_state.rows[0],
	};
	(void)ui_bind(&tr_state.block.view, IW3_TR_LIST, binding);
	ui_update_view(&tr_state.block.view);
}

dd_string iw3_folder_search_row_path(uint64_t key)
{
	if (key == 0 || key > fs_state.row_count)
	{
		return iw3_string_empty();
	}
	return fs_state.rows[key - 1].path;
}

void iw3_app_dialogs_test_views(iw3_dialog_test_view_fn* visit, void* ctx)
{
	visit(ctx, &fs_state.block.view, &folder_search_view);
	visit(ctx, &ow_state.block.view, &open_with_view);
	visit(ctx, &rn_state.block.view, &rename_view);
	visit(ctx, &tr_state.block.view, &transfer_report_view);
}

ui_view* iw3_dialog_test_folder_search(ui_window* w, dd_view_string candidates, dd_string seed, iw3_folder_pick_fn* fn,
                                       void* ctx)
{
	if (fs_state.open || fn == NULL)
	{
		return NULL;
	}
	reset_folder_search();
	fs_state.synthetic = true;
	fs_state.fn = fn;
	fs_state.ctx = ctx;
	fs_state.initial_query = true;
	iw3_text_copy(dd_slice_of(fs_state.block.edit_buf, sizeof fs_state.block.edit_buf), seed);
	iw3_array_init(&fs_state.base, sizeof(iw3_folder_candidate));
	for (size_t i = 0; i < candidates.len; ++i)
	{
		iw3_folder_candidate* c = (iw3_folder_candidate*)iw3_array_push(&fs_state.base);
		if (c == NULL)
		{
			iw3_array_free(&fs_state.base);
			return NULL;
		}
		*c = make_folder_candidate(candidates.p[i], iw3_cs("Recent"), iw3_cs("Recent"), IW3_ICON_FOLDER, 0, 100);
	}
	if (show_folder_search(w, iw3_cs("Copy to")) != DD_OK)
	{
		iw3_array_free(&fs_state.base);
		return NULL;
	}
	return &fs_state.block.view;
}

ui_view* iw3_dialog_test_open_with(ui_window* w, dd_view_string names, iw3_open_with_test_fn* fn, void* ctx)
{
	if (ow_state.open || fn == NULL || names.len > IW3_DLG_MAX_OW_ENTRIES)
	{
		return NULL;
	}
	memset(&ow_state, 0, sizeof ow_state);
	ow_state.test_choice = fn;
	ow_state.test_ctx = ctx;
	iw3_array_init(&ow_state.selected, sizeof(dd_string));
	dd_string* item = (dd_string*)iw3_array_push(&ow_state.selected);
	if (item == NULL)
	{
		return NULL;
	}
	*item = iw3_cs("synthetic-selection.jpg");
	for (size_t i = 0; i < names.len; ++i)
	{
		ow_state.entries[ow_state.entry_count++].name = iw3_intern(names.p[i]);
	}
	if (show_open_with(w) != DD_OK)
	{
		iw3_array_free(&ow_state.selected);
		return NULL;
	}
	return &ow_state.block.view;
}

dd_status iw3_dialog_test_set_previews(ui_view* view, const iw3_image* const* images, size_t count, size_t total,
                                       draw_textures* table)
{
	if (view == NULL || !ui_view_shown(view) || images == NULL || count > IW3_DLG_MAX_PREVIEWS || count > total)
	{
		return DD_INVALID_ARGUMENT;
	}
	iw3_preview_strip* strip;
	uint32_t id;
	if (view == &fs_state.block.view && fs_state.synthetic)
	{
		fs_state.total_selected = total;
		strip = &fs_state.previews;
		id = IW3_FS_PREVIEWS;
	}
	else if (view == &ow_state.block.view && ow_state.test_choice != NULL && total == ow_state.selected.count)
	{
		strip = &ow_state.previews;
		id = IW3_OW_PREVIEWS;
	}
	else
	{
		return DD_INVALID_ARGUMENT;
	}
	iw3_preview_strip_clear(strip);
	for (size_t i = 0; i < count; ++i)
	{
		strip->images[i] = iw3_image_retain(images[i]);
	}
	strip->count = count;
	iw3_preview_strip_publish(strip, table);
	ui_show(view, id, count > 0);
	ui_update(view, id);
	return DD_OK;
}

void iw3_app_dialogs_reset(void)
{
	if (fs_state.open)
	{
		ui_view_close(&fs_state.block.view);
	}
	if (ow_state.open)
	{
		ui_view_close(&ow_state.block.view);
	}
	if (rn_state.open)
	{
		ui_view_close(&rn_state.block.view);
	}
	if (tr_state.open)
	{
		ui_view_close(&tr_state.block.view);
	}
	reset_folder_search();
	memset(&ow_state, 0, sizeof ow_state);
	memset(&rn_state, 0, sizeof rn_state);
	memset(&tr_state, 0, sizeof tr_state);
}
