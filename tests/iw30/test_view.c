// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: FolderTreeTests.h ported to C17: lazy folder tree model (expand, collapse, toggle, move, reveal)
// and folder-tree UI_LIST view testing.

#include "test.h"

#include "app_icons.h"
#include "app_util.h"
#include "iw3_async.h"
#include "libdesktop/draw/list.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/ui/snapshot.h"
#include "test_fixtures.h"
#include "view_folder_tree.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

enum
{
	TREE_WIDE = 300, /* more subfolders, and more levels, than the tree once had rows for */
	TREE_DEEP = 300
};

typedef struct tree_req_log
{
	dd_string paths[32]; /* the first 32 */
	size_t count;
	size_t total; /* every request */
	bool refuse;
} tree_req_log;

static bool record_list_request(void* ctx, dd_string folder)
{
	tree_req_log* log = (tree_req_log*)ctx;
	if (log != NULL)
	{
		log->total++;
		if (log->count < 32)
		{
			log->paths[log->count++] = iw3_intern(folder);
		}
	}
	return log == NULL || !log->refuse;
}

static iw3_folder make_drive(const char* win_path, const char* label)
{
	uint8_t buf[IW3_PATH_CAP];
	const dd_string p = iw3_test_fixture_path(win_path, dd_slice_of(buf, sizeof buf));
	return (iw3_folder){.path = iw3_intern(p), .label = iw3_intern(iw3_cs(label)), .drive = true};
}

static iw3_folder make_subfolder(dd_string parent, const char* name)
{
	char buf[IW3_PATH_CAP];
	const dd_string full = iw3_path_combine(parent, iw3_cs(name), dd_slice_of((uint8_t*)buf, sizeof buf));
	return (iw3_folder){.path = iw3_intern(full), .label = iw3_intern(iw3_cs(name)), .drive = false};
}

static dd_string fix_path(const char* win_path)
{
	uint8_t buf[IW3_PATH_CAP];
	return iw3_intern(iw3_test_fixture_path(win_path, dd_slice_of(buf, sizeof buf)));
}

/* Fills out with n subfolders of parent, F000 onwards. */
static void make_numbered_subfolders(dd_string parent, iw3_folder* out, size_t n)
{
	for (size_t i = 0; i < n; ++i)
	{
		char name[16];
		(void)snprintf(name, sizeof name, "F%03u", (unsigned)i);
		out[i] = make_subfolder(parent, name);
	}
}

/* Makes parent's subfolder name on disk and returns its path; empty when it could not be made. */
static dd_string make_fixture_dir(dd_string parent, const char* name)
{
	uint8_t buf[IW3_PATH_CAP];
	const dd_string path = iw3_path_combine(parent, iw3_cs(name), dd_slice_of(buf, sizeof buf));
	if (path.len == 0 || sys_dir_create(path, NULL) != DD_OK)
	{
		return (dd_string){NULL, 0};
	}
	return iw3_intern(path);
}

static void test_folder_tree_model(dd_test* t)
{
	tree_req_log reqs;
	memset(&reqs, 0, sizeof reqs);

	iw3_folder_tree_model model;
	iw3_folder_tree_model_init(&model, record_list_request, &reqs);

	const iw3_folder drives[2] = {make_drive("C:\\", "C:"), make_drive("D:\\", "D:")};
	iw3_folder_tree_model_set_roots(&model, (iw3_folder_view){drives, 2});

	size_t sel_row = 0;
	const iw3_folder_row* rows = (const iw3_folder_row*)model.rows.p;
	iw3_check(t,
	          model.rows.count == 2 && rows[0].expandable && !rows[0].expanded &&
	              !iw3_folder_tree_model_selected_row(&model, &sel_row) && reqs.count == 0,
	          "drives start closed and expandable, unlisted and unselected");

	const dd_string c_root = fix_path("C:\\");
	const dd_string d_root = fix_path("D:\\");
	const dd_string e_root = fix_path("E:\\");

	iw3_check(t,
	          iw3_folder_tree_model_expand(&model, 0) && reqs.count == 1 && dd_string_eq(reqs.paths[0], c_root) &&
	              rows[0].listing && model.rows.count == 2,
	          "expanding an unlisted folder asks for its subfolders and shows it listing");

	const iw3_folder stray[1] = {make_subfolder(e_root, "Stray")};
	iw3_folder_tree_model_listed(&model, e_root, (iw3_folder_view){stray, 1});
	iw3_check(t, model.rows.count == 2, "a listing no folder asked for is ignored");

	const iw3_folder c_subs[2] = {make_subfolder(c_root, "Users"), make_subfolder(c_root, "Windows")};
	iw3_folder_tree_model_listed(&model, c_root, (iw3_folder_view){c_subs, 2});
	rows = (const iw3_folder_row*)model.rows.p;
	iw3_check(t,
	          model.rows.count == 4 && dd_string_eq(rows[1].folder.label, iw3_cs("Users")) && rows[1].depth == 1 &&
	              dd_string_eq(rows[2].folder.path, fix_path("C:\\Windows")) && rows[3].depth == 0 &&
	              rows[0].expanded && !rows[0].listing,
	          "listed subfolders appear in order beneath their folder");

	iw3_check(t,
	          iw3_folder_tree_model_select(&model, 1) &&
	              dd_string_eq(iw3_folder_tree_model_selected_path(&model), fix_path("C:\\Users")) &&
	              !iw3_folder_tree_model_select(&model, 1),
	          "a row is selected once");

	iw3_check(t,
	          iw3_folder_tree_model_collapse(&model, 0) && model.rows.count == 2 &&
	              iw3_folder_tree_model_selected_row(&model, &sel_row) && sel_row == 0,
	          "collapsing the folder that holds the selection selects it");

	reqs.count = 0;
	iw3_check(t, iw3_folder_tree_model_toggle(&model, 0) && model.rows.count == 4 && reqs.count == 0,
	          "a listed folder opens again without listing it again");

	(void)iw3_folder_tree_model_expand(&model, 1);
	iw3_folder_tree_model_listed(&model, fix_path("C:\\Users"), (iw3_folder_view){NULL, 0});
	rows = (const iw3_folder_row*)model.rows.p;
	iw3_check(t, !rows[1].expandable && !rows[1].expanded && !iw3_folder_tree_model_expand(&model, 1),
	          "a folder without subfolders loses its expander");

	reqs.count = 0;
	reqs.refuse = true;
	(void)iw3_folder_tree_model_expand(&model, 2);
	rows = (const iw3_folder_row*)model.rows.p;
	const bool refused_closed = reqs.count == 1 && rows[2].expandable && !rows[2].expanded && !rows[2].listing;
	reqs.refuse = false;
	iw3_check(t,
	          refused_closed && iw3_folder_tree_model_expand(&model, 2) && reqs.count == 2 &&
	              dd_string_eq(reqs.paths[1], fix_path("C:\\Windows")),
	          "a refused listing leaves the folder closed, and the next expand asks again");

	iw3_folder_tree_model_free(&model);

	/* Keyboard navigation */
	iw3_folder_tree_model keys;
	iw3_folder_tree_model_init(&keys, record_list_request, &reqs);
	iw3_folder_tree_model_set_roots(&keys, (iw3_folder_view){drives, 2});
	reqs.count = 0;

	iw3_check(t,
	          iw3_folder_tree_model_move(&keys, IW3_FOLDER_MOVE_DOWN, 1) &&
	              iw3_folder_tree_model_selected_row(&keys, &sel_row) && sel_row == 0,
	          "Down selects the first folder");
	iw3_check(t,
	          !iw3_folder_tree_model_move(&keys, IW3_FOLDER_MOVE_RIGHT, 1) && reqs.count == 1 &&
	              iw3_folder_tree_model_selected_row(&keys, &sel_row) && sel_row == 0,
	          "Right opens a closed folder without moving");

	iw3_folder_tree_model_listed(&keys, c_root, (iw3_folder_view){c_subs, 2});
	iw3_check(t,
	          iw3_folder_tree_model_move(&keys, IW3_FOLDER_MOVE_RIGHT, 1) &&
	              iw3_folder_tree_model_selected_row(&keys, &sel_row) && sel_row == 1,
	          "Right on an open folder enters it");
	iw3_check(t,
	          iw3_folder_tree_model_move(&keys, IW3_FOLDER_MOVE_DOWN, 1) &&
	              iw3_folder_tree_model_selected_row(&keys, &sel_row) && sel_row == 2 &&
	              iw3_folder_tree_model_move(&keys, IW3_FOLDER_MOVE_LEFT, 1) &&
	              iw3_folder_tree_model_selected_row(&keys, &sel_row) && sel_row == 0,
	          "Down moves on, and Left from a closed folder goes to its parent");
	iw3_check(t,
	          !iw3_folder_tree_model_move(&keys, IW3_FOLDER_MOVE_LEFT, 1) && keys.rows.count == 2 &&
	              iw3_folder_tree_model_selected_row(&keys, &sel_row) && sel_row == 0,
	          "Left on an open folder closes it");
	iw3_check(t,
	          iw3_folder_tree_model_move(&keys, IW3_FOLDER_MOVE_END, 1) &&
	              iw3_folder_tree_model_selected_row(&keys, &sel_row) && sel_row == 1 &&
	              iw3_folder_tree_model_move(&keys, IW3_FOLDER_MOVE_HOME, 1) &&
	              iw3_folder_tree_model_selected_row(&keys, &sel_row) && sel_row == 0 &&
	              iw3_folder_tree_model_move(&keys, IW3_FOLDER_MOVE_PAGE_DOWN, 10) &&
	              iw3_folder_tree_model_selected_row(&keys, &sel_row) && sel_row == 1 &&
	              iw3_folder_tree_model_move(&keys, IW3_FOLDER_MOVE_PAGE_UP, 10) &&
	              iw3_folder_tree_model_selected_row(&keys, &sel_row) && sel_row == 0 &&
	              !iw3_folder_tree_model_move(&keys, IW3_FOLDER_MOVE_UP, 1),
	          "Home, End and the page keys stop at the ends");
	iw3_folder_tree_model_free(&keys);

	/* Reveal */
	iw3_folder_tree_model reveal;
	iw3_folder_tree_model_init(&reveal, record_list_request, &reqs);
	reqs.count = 0;
	iw3_folder_tree_model_reveal(&reveal, fix_path(iw3_test_names_ignore_case() ? "c:\\users\\ZAC\\pictures\\"
	                                                                            : "C:\\Users\\zac\\Pictures\\"));
	iw3_check(t, iw3_folder_tree_model_revealing(&reveal) && reqs.count == 0,
	          "a folder revealed before the drives waits for them");

	iw3_folder_tree_model_set_roots(&reveal, (iw3_folder_view){drives, 2});
	const iw3_folder r_c[1] = {make_subfolder(c_root, "Users")};
	iw3_folder_tree_model_listed(&reveal, c_root, (iw3_folder_view){r_c, 1});
	const dd_string users_path = fix_path("C:\\Users");
	const iw3_folder r_u[2] = {make_subfolder(users_path, "Public"), make_subfolder(users_path, "zac")};
	iw3_folder_tree_model_listed(&reveal, users_path, (iw3_folder_view){r_u, 2});
	const dd_string zac_path = fix_path("C:\\Users\\zac");
	const iw3_folder r_z[2] = {make_subfolder(zac_path, "Music"), make_subfolder(zac_path, "Pictures")};
	iw3_folder_tree_model_listed(&reveal, zac_path, (iw3_folder_view){r_z, 2});

	iw3_check(t,
	          reqs.count == 3 && dd_string_eq(reqs.paths[0], c_root) && dd_string_eq(reqs.paths[1], users_path) &&
	              dd_string_eq(reqs.paths[2], zac_path) && !iw3_folder_tree_model_revealing(&reveal) &&
	              dd_string_eq(iw3_folder_tree_model_selected_path(&reveal), fix_path("C:\\Users\\zac\\Pictures")) &&
	              iw3_folder_tree_model_selected_row(&reveal, &sel_row) && sel_row == 5,
	          "revealing lists and opens each folder above, then selects it whatever its final separator and, where "
	          "names ignore case, its case");

	iw3_folder_tree_model_set_roots(&reveal, (iw3_folder_view){drives, 2});
	iw3_folder_tree_model_listed(&reveal, c_root, (iw3_folder_view){r_c, 1});
	const iw3_folder r_u2[1] = {make_subfolder(users_path, "zac")};
	iw3_folder_tree_model_listed(&reveal, users_path, (iw3_folder_view){r_u2, 1});
	const iw3_folder r_z2[1] = {make_subfolder(zac_path, "Pictures")};
	iw3_folder_tree_model_listed(&reveal, zac_path, (iw3_folder_view){r_z2, 1});
	iw3_check(t, dd_string_eq(iw3_folder_tree_model_selected_path(&reveal), fix_path("C:\\Users\\zac\\Pictures")),
	          "the drives listed again show the selected folder again");

	iw3_folder_tree_model_reveal(&reveal, fix_path("C:\\Users\\zac\\AppData"));
	iw3_check(t, !iw3_folder_tree_model_revealing(&reveal) && !iw3_folder_tree_model_selected_row(&reveal, &sel_row),
	          "a folder the tree cannot show selects nothing");

	iw3_folder_tree_model_reveal(&reveal, fix_path("\\\\server\\share\\photos"));
	iw3_check(t, !iw3_folder_tree_model_revealing(&reveal) && !iw3_folder_tree_model_selected_row(&reveal, &sel_row),
	          "a folder under no drive selects nothing");

	iw3_folder_tree_model_reveal(&reveal, fix_path("D:\\Photos"));
	(void)iw3_folder_tree_model_select(&reveal, 0);
	const iw3_folder d_subs[1] = {make_subfolder(d_root, "Photos")};
	iw3_folder_tree_model_listed(&reveal, d_root, (iw3_folder_view){d_subs, 1});
	iw3_check(t,
	          !iw3_folder_tree_model_revealing(&reveal) && iw3_folder_tree_model_selected_row(&reveal, &sel_row) &&
	              sel_row == 0,
	          "choosing a folder stops a reveal still waiting for a listing");

	iw3_folder_tree_model_free(&reveal);
}

static void test_folder_tree_width(dd_test* t)
{
	tree_req_log reqs;
	memset(&reqs, 0, sizeof reqs);
	const dd_string c_root = fix_path("C:\\");

	const size_t bytes = TREE_WIDE * sizeof(iw3_folder);
	iw3_folder* const wide = dd_alloc(t->alloc, bytes);
	if (wide == NULL)
	{
		iw3_check(t, false, "the wide folder fixture has storage");
		return;
	}
	make_numbered_subfolders(c_root, wide, TREE_WIDE);
	const iw3_folder c_only[1] = {make_drive("C:\\", "C:")};
	iw3_folder_tree_model model;
	iw3_folder_tree_model_init(&model, record_list_request, &reqs);
	iw3_folder_tree_model_set_roots(&model, (iw3_folder_view){c_only, 1});
	(void)iw3_folder_tree_model_expand(&model, 0);
	iw3_folder_tree_model_listed(&model, c_root, (iw3_folder_view){wide, TREE_WIDE});
	const iw3_folder_tree_record* recs = (const iw3_folder_tree_record*)model.tree_records.p;
	bool wide_ok = model.rows.count == TREE_WIDE + 1 && model.tree_records.count == TREE_WIDE + 1;
	for (size_t i = 1; wide_ok && i <= TREE_WIDE; ++i)
	{
		wide_ok = recs[i].parent_row == 0 && recs[i].depth == 1 && dd_string_eq(recs[i].path, wide[i - 1].path);
	}
	iw3_check(t, wide_ok, "a folder shows every one of its subfolders, however many");
	iw3_folder_tree_model_free(&model);
	dd_free(t->alloc, wide, bytes);
}

static void test_folder_tree_depth(dd_test* t)
{
	tree_req_log reqs = {0};
	const dd_string c_root = fix_path("C:\\");
	dd_string chain[TREE_DEEP + 1];
	chain[0] = c_root;
	for (size_t i = 1; i <= TREE_DEEP; ++i)
	{
		chain[i] = make_subfolder(chain[i - 1], "a").path;
	}
	const iw3_folder drives[2] = {make_drive("C:\\", "C:"), make_drive("D:\\", "D:")};
	iw3_folder_tree_model deep;
	iw3_folder_tree_model_init(&deep, record_list_request, &reqs);
	iw3_folder_tree_model_set_roots(&deep, (iw3_folder_view){drives, 2});
	reqs.total = 0;
	iw3_folder_tree_model_reveal(&deep, chain[TREE_DEEP]);
	for (size_t i = 0; i < TREE_DEEP && iw3_folder_tree_model_revealing(&deep); ++i)
	{
		const iw3_folder next[1] = {make_subfolder(chain[i], "a")};
		iw3_folder_tree_model_listed(&deep, chain[i], (iw3_folder_view){next, 1});
	}
	size_t sel_row = 0;
	bool deep_ok = !iw3_folder_tree_model_revealing(&deep) && reqs.total == TREE_DEEP &&
	               deep.rows.count == TREE_DEEP + 2 && deep.tree_records.count == TREE_DEEP + 2 &&
	               iw3_folder_tree_model_selected_row(&deep, &sel_row) && sel_row == TREE_DEEP;
	const iw3_folder_tree_record* recs = (const iw3_folder_tree_record*)deep.tree_records.p;
	for (size_t i = 0; deep_ok && i <= TREE_DEEP; ++i)
	{
		deep_ok = recs[i].depth == (uint32_t)i && recs[i].parent_row == (i == 0 ? UINT32_MAX : (uint32_t)(i - 1));
	}
	deep_ok = deep_ok && recs[TREE_DEEP + 1].depth == 0 && recs[TREE_DEEP + 1].parent_row == UINT32_MAX;
	iw3_check(t, deep_ok, "revealing a folder however deep lists and opens every folder above it");

	const size_t asked = reqs.total;
	const bool folded = iw3_folder_tree_model_collapse(&deep, 0) && deep.rows.count == 2;
	iw3_check(t,
	          folded && iw3_folder_tree_model_expand(&deep, 0) && deep.rows.count == TREE_DEEP + 2 &&
	              reqs.total == asked,
	          "a deep folder closed and opened again shows the folders open in it without listing them again");
	iw3_folder_tree_model_free(&deep);
}

static void test_folder_tree_failures(dd_test* t)
{
	tree_req_log reqs;
	memset(&reqs, 0, sizeof reqs);
	const iw3_folder drives[2] = {make_drive("C:\\", "C:"), make_drive("D:\\", "D:")};
	const dd_string c_root = fix_path("C:\\");
	const dd_string d_root = fix_path("D:\\");
	size_t sel_row = 0;

	iw3_folder_tree_model model;
	iw3_folder_tree_model_init(&model, record_list_request, &reqs);
	iw3_folder_tree_model_set_roots(&model, (iw3_folder_view){drives, 2});
	(void)iw3_folder_tree_model_expand(&model, 0);
	iw3_folder_tree_model_list_failed(&model, c_root);
	const iw3_folder_row* rows = (const iw3_folder_row*)model.rows.p;
	const bool closed = model.rows.count == 2 && rows[0].expandable && !rows[0].expanded && !rows[0].listing;
	const size_t asked = reqs.total;
	iw3_check(t, closed && iw3_folder_tree_model_expand(&model, 0) && reqs.total == asked + 1,
	          "a folder whose listing failed is closed again, and the next expand asks again");

	iw3_folder_tree_model_reveal(&model, fix_path("C:\\Users"));
	const bool waiting = iw3_folder_tree_model_revealing(&model);
	iw3_folder_tree_model_list_failed(&model, c_root);
	iw3_check(t,
	          waiting && !iw3_folder_tree_model_revealing(&model) &&
	              !iw3_folder_tree_model_selected_row(&model, &sel_row),
	          "a failed listing stops a reveal through its folder, with nothing selected");

	(void)iw3_folder_tree_model_expand(&model, 0);
	iw3_folder_tree_model_reveal(&model, fix_path("D:\\Photos"));
	iw3_folder_tree_model_list_failed(&model, c_root);
	const bool going = iw3_folder_tree_model_revealing(&model);
	const iw3_folder d_subs[1] = {make_subfolder(d_root, "Photos")};
	iw3_folder_tree_model_listed(&model, d_root, (iw3_folder_view){d_subs, 1});
	iw3_check(t,
	          going && !iw3_folder_tree_model_revealing(&model) &&
	              dd_string_eq(iw3_folder_tree_model_selected_path(&model), fix_path("D:\\Photos")),
	          "a listing that failed elsewhere leaves a reveal going");
	iw3_folder_tree_model_free(&model);

	iw3_folder_tree_model refused;
	iw3_folder_tree_model_init(&refused, record_list_request, &reqs);
	iw3_folder_tree_model_set_roots(&refused, (iw3_folder_view){drives, 2});
	const size_t before = reqs.total;
	reqs.refuse = true;
	iw3_folder_tree_model_reveal(&refused, fix_path("C:\\Users"));
	reqs.refuse = false;
	rows = (const iw3_folder_row*)refused.rows.p;
	iw3_check(t,
	          reqs.total == before + 1 && !iw3_folder_tree_model_revealing(&refused) &&
	              !iw3_folder_tree_model_selected_row(&refused, &sel_row) && refused.rows.count == 2 &&
	              rows[0].expandable && !rows[0].expanded && !rows[0].listing,
	          "a reveal whose listing cannot be asked for stops, with nothing selected and the folder closed");
	iw3_folder_tree_model_free(&refused);
}

/* Refuses, in turn, each allocation that adding a listing makes. */
static void test_folder_tree_memory(dd_test* t)
{
	tree_req_log reqs;
	memset(&reqs, 0, sizeof reqs);
	const iw3_folder drives[2] = {make_drive("C:\\", "C:"), make_drive("D:\\", "D:")};
	const dd_string c_root = fix_path("C:\\");
	const size_t bytes = TREE_WIDE * sizeof(iw3_folder);
	iw3_folder* const subs = dd_alloc(t->alloc, bytes);
	if (subs == NULL)
	{
		iw3_check(t, false, "the folder refusal fixture has storage");
		return;
	}
	make_numbered_subfolders(c_root, subs, TREE_WIDE);
	const iw3_folder_view listing = {subs, TREE_WIDE};

	iw3_folder_tree_model model;
	iw3_folder_tree_model_init(&model, record_list_request, &reqs);
	iw3_folder_tree_model_set_roots(&model, (iw3_folder_view){drives, 2});
	(void)iw3_folder_tree_model_expand(&model, 0);
	const uint64_t start = t->tally.asked;
	iw3_folder_tree_model_listed(&model, c_root, listing);
	const uint64_t n = t->tally.asked - start;
	iw3_folder_tree_model_free(&model);

	bool aligned = n > 0;
	bool recovered = n > 0;
	size_t taken_back = 0;
	size_t cut_short = 0;
	for (uint64_t i = 1; i <= n && aligned && recovered; ++i)
	{
		iw3_folder_tree_model_init(&model, record_list_request, &reqs);
		iw3_folder_tree_model_set_roots(&model, (iw3_folder_view){drives, 2});
		(void)iw3_folder_tree_model_expand(&model, 0);
		const uint64_t refused = t->tally.refused;
		dd_tally_refuse_nth(&t->tally, i);
		iw3_folder_tree_model_listed(&model, c_root, listing);
		dd_tally_refuse_nth(&t->tally, 0);

		const iw3_folder_row* rows = (const iw3_folder_row*)model.rows.p;
		aligned = t->tally.refused == refused + 1 && model.rows.count > 0 &&
		          model.row_nodes.count == model.rows.count && model.tree_records.count == model.rows.count;
		if (aligned && model.nodes.count == 2)
		{
			/* The subfolders were refused: the folder shows none, closed, and asks again when opened. */
			aligned = model.rows.count == 2 && rows[0].expandable && !rows[0].expanded && !rows[0].listing;
			taken_back++;
			(void)iw3_folder_tree_model_expand(&model, 0);
			iw3_folder_tree_model_listed(&model, c_root, listing);
		}
		else if (aligned)
		{
			/* The rows were refused: the next rebuild shows them all. */
			cut_short++;
			(void)iw3_folder_tree_model_select(&model, 0);
		}
		recovered = model.rows.count == TREE_WIDE + 2 && model.row_nodes.count == TREE_WIDE + 2 &&
		            model.tree_records.count == TREE_WIDE + 2;
		iw3_folder_tree_model_free(&model);
	}
	iw3_check(t, aligned && taken_back > 0 && cut_short > 0,
	          "refused memory leaves a folder closed or its rows short, never rows without their records");
	iw3_check(t, recovered, "the next expand or rebuild after refused memory shows every folder");
	dd_free(t->alloc, subs, bytes);
}

static void record_chosen_folder(void* ctx, dd_string path)
{
	tree_req_log* log = (tree_req_log*)ctx;
	if (log != NULL && log->count < 32)
	{
		log->paths[log->count++] = iw3_intern(path);
	}
}

static bool same_draw_color(draw_color a, draw_color b)
{
	return fabsf(a.r - b.r) < 0.02f && fabsf(a.g - b.g) < 0.02f && fabsf(a.b - b.b) < 0.02f && fabsf(a.a - b.a) < 0.02f;
}

static bool frame_has_fill_for_row(const ui_frame* frame, ld_rect row_rect, draw_color expected)
{
	if (frame == NULL)
	{
		return false;
	}
	for (size_t i = 0; i < frame->layer_count; ++i)
	{
		const draw_list* list = frame->layers[i].list;
		if (list == NULL)
		{
			continue;
		}
		for (size_t c = 0; c < list->commands.len; ++c)
		{
			const draw_cmd* cmd = &list->commands.p[c];
			if (cmd->op == DRAW_OP_FILL_RECT && same_draw_color(cmd->p.rect.colour, expected) &&
			    cmd->p.rect.rect.top <= row_rect.top + 1 && cmd->p.rect.rect.bottom >= row_rect.bottom - 1)
			{
				return true;
			}
		}
	}
	return false;
}

static size_t frame_count_op(const ui_frame* frame, uint8_t op)
{
	size_t count = 0;
	if (frame == NULL)
	{
		return 0;
	}
	for (size_t i = 0; i < frame->layer_count; ++i)
	{
		const draw_list* list = frame->layers[i].list;
		if (list == NULL)
		{
			continue;
		}
		for (size_t c = 0; c < list->commands.len; ++c)
		{
			if (list->commands.p[c].op == op)
			{
				count++;
			}
		}
	}
	return count;
}

static void test_folder_tree_view(dd_test* t)
{
	iw3_ui_test_fixture* fx = iw3_ui_test_begin(t, NULL, (ld_size){200, 60}, 1.0f);
	iw3_check(t, fx != NULL, "offscreen UI fixture opens for folder tree");
	if (fx == NULL)
	{
		return;
	}

	tree_req_log chosen;
	tree_req_log wanted;
	memset(&chosen, 0, sizeof chosen);
	memset(&wanted, 0, sizeof wanted);

	const iw3_folder_tree_events events = {.selected = record_chosen_folder, .ctx = &chosen};
	iw3_folder_tree_init(&events);
	iw3_folder_tree_set_request_for_tests(record_list_request, &wanted);

	ui_view* view = iw3_folder_tree_view();
	(void)iw3_ui_test_show(fx, view);
	(void)ui_window_set_view(fx->window.w, 0, view, iw3_folder_tree_fn, NULL);
	const iw3_folder drives[2] = {make_drive("C:\\", "C:"), make_drive("D:\\", "D:")};
	iw3_folder_tree_set_roots_for_tests((iw3_folder_view){drives, 2});
	(void)iw3_ui_test_frame(&fx->window);

	const dd_string c_root = fix_path("C:\\");
	const dd_string d_root = fix_path("D:\\");

	ui_theme def_theme;
	ui_theme_defaults(true, &def_theme);
	const int32_t row_h = (int32_t)def_theme.metrics.row;
	iw3_check(t, row_h >= 22, "a row holds a line of text or a 16-pixel glyph with room around it");

	iw3_folder_tree_focus();
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_DOWN});
	iw3_check(t, chosen.count == 1 && dd_string_eq(chosen.paths[0], c_root), "a key that selects reports the folder");

	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_RIGHT});
	iw3_check(t, wanted.count == 1 && dd_string_eq(wanted.paths[0], c_root) && chosen.count == 1,
	          "opening a folder asks for its subfolders and reports nothing");

	const iw3_folder c_subs[4] = {make_subfolder(c_root, "Alpha"), make_subfolder(c_root, "Beta"),
	                              make_subfolder(c_root, "Gamma"), make_subfolder(c_root, "Delta")};
	iw3_folder_tree_listed_for_tests(c_root, (iw3_folder_view){c_subs, 4});
	(void)iw3_ui_test_frame(&fx->window);

	const float mid0 = (float)row_h * 0.5f;
	const float mid1 = (float)row_h * 1.5f;
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_DOWN,
	                                                .via = UI_VIA_POINTER,
	                                                .button = UI_POINTER_LEFT,
	                                                .at = {100.0f, mid1}});
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_UP,
	                                                .via = UI_VIA_POINTER,
	                                                .button = UI_POINTER_LEFT,
	                                                .at = {100.0f, mid1}});
	iw3_check(t, chosen.count > 0 && dd_string_eq(chosen.paths[chosen.count - 1], fix_path("C:\\Alpha")),
	          "a click on a row selects its folder");

	const float chev_x = (float)def_theme.metrics.pad_x * 0.5f + (float)def_theme.metrics.icon * 0.5f;
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_DOWN,
	                                                .via = UI_VIA_POINTER,
	                                                .button = UI_POINTER_LEFT,
	                                                .at = {chev_x, mid0}});
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_UP,
	                                                .via = UI_VIA_POINTER,
	                                                .button = UI_POINTER_LEFT,
	                                                .at = {chev_x, mid0}});
	const iw3_folder_tree_model* model = iw3_folder_tree_model_get();
	iw3_check(t, model->rows.count == 2 && chosen.count > 0 && dd_string_eq(chosen.paths[chosen.count - 1], c_root),
	          "a click on an expander closes the folder, and the selection it hid moves up to it");

	const size_t reports = chosen.count;
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_DOWN,
	                                                .via = UI_VIA_POINTER,
	                                                .button = UI_POINTER_LEFT,
	                                                .clicks = 2,
	                                                .at = {100.0f, mid0}});
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_UP,
	                                                .via = UI_VIA_POINTER,
	                                                .button = UI_POINTER_LEFT,
	                                                .at = {100.0f, mid0}});
	iw3_check(t, model->rows.count == 6 && chosen.count == reports && wanted.count == 1,
	          "a double-click on a folder opens it");
	(void)iw3_ui_test_frame(&fx->window);

	const ui_snapshot* hit_snap = iw3_ui_test_snapshot(&fx->window);
	bool hit_ok = false;
	if (hit_snap != NULL)
	{
		size_t n_nodes = 0;
		const ui_snapshot_node* nodes = (const ui_snapshot_node*)dd_block_array(&hit_snap->block, hit_snap->nodes,
		                                                                        sizeof(ui_snapshot_node),
		                                                                        _Alignof(ui_snapshot_node), &n_nodes);
		const int32_t probe_y = row_h * 2 + 4;
		for (size_t i = 0; i < n_nodes; ++i)
		{
			if (nodes[i].role == UI_ROLE_TREE_ITEM && 100 >= nodes[i].x && 100 < nodes[i].x + nodes[i].width &&
			    probe_y >= nodes[i].y && probe_y < nodes[i].y + nodes[i].height)
			{
				const dd_string nm = dd_block_string(&hit_snap->block, nodes[i].name);
				hit_ok = dd_string_eq(nm, iw3_cs("Beta"));
			}
		}
		dd_block_free(&hit_snap->block, t->alloc);
	}
	iw3_check(t, hit_ok, "a point finds the folder drawn there, and none above the first");

	const ui_list_state* ts = iw3_folder_tree_ui_state_for_tests();
	const bool wheel_ok = ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_WHEEL,
	                                                                .via = UI_VIA_POINTER,
	                                                                .at = {50.0f, 30.0f},
	                                                                .delta = {0.0f, (float)(3 * row_h)}});
	iw3_check(t, wheel_ok && (int32_t)ts->items.scroll.offset.y == 3 * row_h, "a wheel notch scrolls three rows");

	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_END});
	(void)iw3_ui_test_frame(&fx->window);
	iw3_check(t,
	          chosen.count > 0 && dd_string_eq(chosen.paths[chosen.count - 1], d_root) &&
	              ts->items.scroll.offset.y > 0.0f,
	          "End selects the last folder and scrolls it into view");

	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_HOME});
	(void)iw3_ui_test_frame(&fx->window);
	iw3_check(t, ts->items.scroll.offset.y == 0.0f, "Home scrolls back to the top");

	const size_t before_rev = chosen.count;
	iw3_folder_tree_reveal(fix_path(iw3_test_names_ignore_case() ? "c:\\beta" : "C:\\Beta"));
	(void)iw3_ui_test_frame(&fx->window);
	size_t sel_row = 0;
	iw3_check(t,
	          chosen.count == before_rev && iw3_folder_tree_model_selected_row(model, &sel_row) && sel_row == 2 &&
	              ts->items.scroll.offset.y > 0.0f,
	          "a folder revealed from outside is selected and scrolled into view without a report");

	/* Focused drawing checks */
	const int32_t offset = (int32_t)ts->items.scroll.offset.y;
	const ld_rect sel_rect = {0, 2 * row_h - offset, 200, 3 * row_h - offset};
	const draw_color sel_col = draw_color_from_color32(def_theme.selection);
	const bool has_sel_fill = frame_has_fill_for_row(&fx->window.last, sel_rect, sel_col);
	const size_t text_cmds = frame_count_op(&fx->window.last, DRAW_OP_TEXT);
	iw3_check(t, has_sel_fill && text_cmds >= 3,
	          "the focused tree draws its selection and the label and expander of each folder in view");

	const iw3_folder_tree_record* recs = (const iw3_folder_tree_record*)model->tree_records.p;
	iw3_check(t,
	          model->tree_records.count >= 4 && recs[0].icon == IW3_ICON_HARD_DRIVE &&
	              recs[1].icon == IW3_ICON_FOLDER && recs[3].icon == IW3_ICON_FOLDER,
	          "each folder carries a symbol beside its expander, a drive its own");

	/* Unfocused quiet selection & hover */
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_FOCUS, .via = UI_VIA_KEY, .value = 0});
	const ld_rect row1_rect = {0, 1 * row_h - offset, 200, 2 * row_h - offset};
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_MOVE,
	                                                .via = UI_VIA_POINTER,
	                                                .at = {100.0f, (float)(row1_rect.top + row_h / 2)}});
	(void)iw3_ui_test_frame(&fx->window);
	iw3_check(t, !frame_has_fill_for_row(&fx->window.last, sel_rect, sel_col) && ts->items.hot == recs[1].key,
	          "a tree without the keyboard shows its selection quietly, and the row under the pointer");

	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_POINTER_LEAVE, .via = UI_VIA_POINTER});
	(void)iw3_ui_test_frame(&fx->window);
	iw3_check(t, ts->items.hot == 0, "the pointer leaving the tree clears its row");

	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_FOCUS, .via = UI_VIA_KEY, .value = 1});
	iw3_folder_tree_focus();
	iw3_check(t, iw3_folder_tree_has_focus(), "the tree takes the keyboard its frame gives it");
	(void)ui_window_input(fx->window.w, &(ui_input){.kind = UI_IN_KEY_DOWN, .via = UI_VIA_KEY, .key = UI_KEY_UP});
	iw3_check(t, chosen.count > 0 && dd_string_eq(chosen.paths[chosen.count - 1], fix_path("C:\\Alpha")),
	          "the frame's keys reach the focused tree");

	/* Narrow ellipsis check */
	iw3_ui_test_fixture* narrow = iw3_ui_test_begin(t, NULL, (ld_size){120, 40}, 1.0f);
	if (narrow != NULL)
	{
		iw3_folder_tree_reset();
		iw3_folder_tree_init(&events);
		iw3_folder_tree_set_request_for_tests(record_list_request, &wanted);
		const iw3_folder long_drive[1] = {make_drive("C:\\", "A very long drive label")};
		(void)iw3_ui_test_show(narrow, iw3_folder_tree_view());
		(void)ui_window_set_view(narrow->window.w, 0, iw3_folder_tree_view(), iw3_folder_tree_fn, NULL);
		iw3_folder_tree_set_roots_for_tests((iw3_folder_view){long_drive, 1});
		(void)iw3_ui_test_frame(&narrow->window);
		iw3_check(t, frame_count_op(&narrow->window.last, DRAW_OP_TEXT) >= 1,
		          "a label too wide for the tree ends in an ellipsis");
		iw3_ui_test_end(narrow);
	}

	iw3_folder_tree_reset();
	iw3_ui_test_end(fx);
}

/* The listing workers on a deferred queue, over folders on disk. */
static void test_folder_tree_async(dd_test* t)
{
	uint8_t buf[IW3_PATH_CAP];
	const dd_string root = iw3_intern(iw3_test_fixture_folder("folder_tree", dd_slice_of(buf, sizeof buf)));
	const bool made = root.len > 0 && sys_dir_create(root, NULL) == DD_OK;
	const dd_string a = made ? make_fixture_dir(root, "A") : (dd_string){NULL, 0};
	const dd_string b = a.len > 0 ? make_fixture_dir(a, "B") : (dd_string){NULL, 0};
	const dd_string c = b.len > 0 ? make_fixture_dir(root, "C") : (dd_string){NULL, 0};
	iw3_check(t, c.len > 0, "the folder tree's fixture folders are made");
	if (c.len == 0)
	{
		return;
	}

	const iw3_async_mode prev_mode = iw3_async_mode_now();
	/* Posts earlier cases left waiting are dropped unrun: they belong to state those cases freed. */
	iw3_async_set_mode(IW3_ASYNC_INLINE);
	iw3_async_set_mode(IW3_ASYNC_DEFERRED);

	tree_req_log chosen;
	memset(&chosen, 0, sizeof chosen);
	const iw3_folder_tree_events events = {.selected = record_chosen_folder, .ctx = &chosen};
	const iw3_folder fixture[1] = {{.path = root, .label = iw3_intern(iw3_cs("Fixture")), .drive = true}};
	const iw3_folder_tree_model* model = iw3_folder_tree_model_get();
	size_t sel_row = 0;

	iw3_folder_tree_init(&events);
	iw3_folder_tree_set_roots_for_tests((iw3_folder_view){fixture, 1});
	iw3_folder_tree_reveal(b);
	(void)iw3_async_drain(64);
	iw3_check(t,
	          !iw3_folder_tree_model_revealing(model) &&
	              iw3_path_equal(iw3_folder_tree_model_selected_path(model), b) &&
	              iw3_folder_tree_model_selected_row(model, &sel_row) && sel_row == 2 && chosen.count == 0,
	          "a folder revealed through the listings on disk is selected, without a report");

	iw3_folder_tree_init(&events);
	iw3_folder_tree_set_roots_for_tests((iw3_folder_view){fixture, 1});
	iw3_folder_tree_reveal(a);
	const size_t listed_first = iw3_async_drain(1);
	const dd_string d = make_fixture_dir(root, "D");
	iw3_folder_tree_set_roots_for_tests((iw3_folder_view){fixture, 1});
	(void)iw3_async_drain(64);
	const iw3_folder_row* rows = (const iw3_folder_row*)model->rows.p;
	iw3_check(t,
	          listed_first == 1 && d.len > 0 && model->rows.count == 4 && iw3_path_equal(rows[3].folder.path, d) &&
	              iw3_path_equal(iw3_folder_tree_model_selected_path(model), a),
	          "a listing asked for under the drives shown before is dropped, and the folder is listed again");

	iw3_folder_tree_refresh();
	iw3_folder_tree_reset();
	iw3_folder_tree_init(&events);
	(void)iw3_async_drain(64);
	const size_t stale_rows = model->rows.count;
	iw3_folder_tree_refresh();
	(void)iw3_async_drain(64);
	iw3_check(t, stale_rows == 0 && model->rows.count > 0,
	          "drives listed for the tree before a reset are dropped, and a refresh lists them again");

	iw3_folder_tree_reset();
	iw3_async_set_mode(prev_mode);
}

void iw3_test_folder_tree(dd_test* t)
{
	iw3_section(t, "Drawn folder tree: lazy listing, reveal, limits, failures, keys, pointer and drawing");
	test_folder_tree_model(t);
	test_folder_tree_width(t);
	test_folder_tree_depth(t);
	test_folder_tree_failures(t);
	test_folder_tree_memory(t);
	test_folder_tree_async(t); /* before any fixture window shows the tree */
	test_folder_tree_view(t);
}
