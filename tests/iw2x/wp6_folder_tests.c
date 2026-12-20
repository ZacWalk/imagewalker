/* WP6 listing check: the open folder's sort, key by key and in both directions, against the listing the legacy logs
   (tests\golden\iw2x\folder\folder.golden; the harness that logged it is not in the repository). The check makes the
   fixture (wp6_fixture.h), opens it, waits for the thumbnail pass (which gives the pictures their sizes), and runs the
   golden's steps in order, each sorting the order the previous step left, as the legacy does. Every step's names must
   equal the golden's, in order. */

#include "iw_app.h"
#include "iw_folder.h"
#include "iw_test.h"
#include "iw_text.h"
#include "wp6_fixture.h"
#include "wp6_golden_text.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

#ifndef IW2X_GOLDEN_DIR
#define IW2X_GOLDEN_DIR "tests/golden/iw2x"
#endif

/* The golden holds 25 steps (OPEN, then each key in both directions) for 34 items. */
#define WP6_GOLDEN_STEPS 25
#define WP6_GOLDEN_BYTES (64u * 1024u)
#define WP6_TIMES_BYTES (16u * 1024u)

/* The sort key a golden label names. */
static bool wp6_key_of(wp6_text label, iw_sort_key* key)
{
	static const struct
	{
		const char* name;
		iw_sort_key key;
	} table[] = {
		{"NAME", IW_SORT_NAME},
		{"TYPE", IW_SORT_TYPE},
		{"SIZE", IW_SORT_SIZE},
		{"MODIFIED", IW_SORT_MODIFIED},
		{"CREATED", IW_SORT_CREATED},
		{"PATH", IW_SORT_PATH},
		{"MODIFIED_TIME", IW_SORT_MODIFIED_TIME},
		{"CREATED_TIME", IW_SORT_CREATED_TIME},
		{"WIDTH", IW_SORT_WIDTH},
		{"HEIGHT", IW_SORT_HEIGHT},
		{"DEPTH", IW_SORT_DEPTH},
		{"DATE_TAKEN", IW_SORT_DATE_TAKEN},
	};
	size_t i;
	for (i = 0; i < sizeof table / sizeof table[0]; ++i)
	{
		if (wp6_text_is(label, table[i].name))
		{
			*key = table[i].key;
			return true;
		}
	}
	return false;
}

/* Whether item index of the open folder is named name (the fixture's names are ASCII). */
static bool wp6_item_is(size_t index, wp6_text name)
{
	iw_item item;
	size_t i;
	if (!iw_folder_item(&app.folder, index, &item) || item.name.len != name.len) return false;
	for (i = 0; i < name.len; ++i)
	{
		if (item.name.p[i] != (wchar_t)(unsigned char)name.p[i]) return false;
	}
	return true;
}

static void wp6_folder_sort_keys_match_the_legacy_listing(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_wstring folder;
	iw_wstring fixture_dir;
	iw_wstring golden_path;
	iw_wstring times_path;
	iw_error error;
	char* golden;
	char* times;
	size_t golden_length = 0;
	size_t times_length = 0;
	size_t cursor = 0;
	uint32_t steps = 0;
	wp6_text line;
	bool ready;

	iw_arena_init_growable(&arena, 8192);
	golden = iw_arena_alloc(&arena, WP6_GOLDEN_BYTES, 1);
	times = iw_arena_alloc(&arena, WP6_TIMES_BYTES, 1);
	IW_TEST_CHECK(ctx, golden != NULL && times != NULL);
	if (golden == NULL || times == NULL)
	{
		iw_arena_free(&arena);
		return;
	}

	IW_TEST_CHECK(ctx, iw_folder_workers_start());
	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder) == IW_OK);
	golden_path = iw_arena_wstring(&arena,
	                               iw_utf8_to_wide(&arena, iw_string_cstr(IW2X_GOLDEN_DIR "/folder/folder.golden")));
	fixture_dir = iw_arena_wstring(&arena, iw_utf8_to_wide(&arena, iw_string_cstr(IW2X_GOLDEN_DIR "/folder/fixture")));
	times_path = iw_arena_wstring(&arena,
	                              iw_utf8_to_wide(&arena, iw_string_cstr(IW2X_GOLDEN_DIR "/folder/fixture_times.txt")));
	ready = wp6_read_file(golden_path.p, golden, WP6_GOLDEN_BYTES, &golden_length) &&
	        wp6_read_file(times_path.p, times, WP6_TIMES_BYTES, &times_length) &&
	        wp6_make_fixture(folder, fixture_dir, times, times_length);
	IW_TEST_CHECK(ctx, ready);
	if (!ready)
	{
		iw_arena_free(&arena);
		return;
	}

	/* The open sorts by name, ascending: the golden's OPEN step. The sort is set first so an earlier check's sort does not
	   change the start. */
	iw_folder_set_sort(&app.folder, IW_SORT_NAME, true);
	IW_TEST_CHECK(ctx, iw_folder_open(&app.folder, folder, &error) == IW_OK);
	IW_TEST_CHECK(ctx, wp6_wait_until_loaded(60000));

	while (wp6_next_line(golden, golden_length, &cursor, &line))
	{
		size_t at = 0;
		wp6_text number;
		wp6_text label;
		wp6_text direction;
		wp6_text name;
		iw_sort_key key = IW_SORT_NAME;
		uint64_t step_number = 0;
		size_t count;
		size_t index = 0;
		bool same;
		char message[128];

		IW_TEST_CHECK(ctx, wp6_text_starts(line, "step "));
		(void)wp6_word(line, &at);
		number = wp6_word(line, &at);
		label = wp6_word(line, &at);
		direction = wp6_word(line, &at);
		IW_TEST_CHECK(ctx, wp6_u64(number, &step_number));
		++steps;

		same = true;
		if (!wp6_text_is(label, "OPEN"))
		{
			same = wp6_key_of(label, &key);
			if (same) iw_folder_set_sort(&app.folder, key, wp6_text_is(direction, "asc"));
		}

		count = iw_folder_count(&app.folder);
		for (;;)
		{
			const size_t saved = cursor;
			if (!wp6_next_line(golden, golden_length, &cursor, &name) || wp6_text_starts(name, "step "))
			{
				cursor = saved;
				break;
			}
			same = same && index < count && wp6_item_is(index, name);
			++index;
		}
		same = same && index == count;

		ctx->checks++;
		if (!same)
		{
			(void)snprintf(message, sizeof message, "step %llu %.*s %.*s matches the legacy listing",
			               (unsigned long long)step_number, (int)label.len, label.p, (int)direction.len, direction.p);
			iw_test_fail(ctx, message, __FILE__, __LINE__);
		}
	}
	IW_TEST_CHECK(ctx, steps == WP6_GOLDEN_STEPS);
	iw_arena_free(&arena);
}

static bool wp6_band_intersects(void* context, size_t index)
{
	const uint32_t hits = *(const uint32_t*)context;
	return (hits & (UINT32_C(1) << index)) != 0;
}

static void wp6_selection_anchor_and_band(iw_check_ctx* ctx)
{
	iw_folder_state folder = {0};
	iw_item items[8] = {0};
	iw_folder_init(&folder);
	folder.items = items;
	folder.item_count = sizeof items / sizeof items[0];

	(void)iw_folder_select(&folder, 1, 0);
	IW_TEST_CHECK(ctx, iw_folder_has_selection(&folder) && !iw_folder_has_multiple_selection(&folder));
	(void)iw_folder_select(&folder, 7, MK_SHIFT);
	IW_TEST_CHECK(ctx, iw_folder_selected_count(&folder) == 7);
	(void)iw_folder_select(&folder, 4, MK_SHIFT);
	IW_TEST_CHECK(ctx, iw_folder_selected_count(&folder) == 4);
	IW_TEST_CHECK(ctx, iw_folder_has_multiple_selection(&folder));
	IW_TEST_CHECK(ctx, iw_folder_focus(&folder) == 4 && (items[1].flags & IW_ITEM_ANCHOR) != 0);

	iw_folder_band_begin(&folder);
	uint32_t single = UINT32_C(1) << 2;
	int32_t last_hit = iw_folder_band_update(&folder, 0, wp6_band_intersects, &single);
	IW_TEST_CHECK(ctx, iw_folder_has_selection(&folder) && !iw_folder_has_multiple_selection(&folder));
	(void)iw_folder_band_end(&folder, last_hit, true);
	IW_TEST_CHECK(ctx, iw_folder_has_multiple_selection(&folder));

	iw_folder_band_begin(&folder);
	uint32_t hits = (UINT32_C(1) << 2) | (UINT32_C(1) << 6);
	last_hit = iw_folder_band_update(&folder, MK_CONTROL, wp6_band_intersects, &hits);
	IW_TEST_CHECK(ctx, last_hit == 6 && (items[2].flags & IW_ITEM_SELECTED) == 0 &&
	                   (items[6].flags & IW_ITEM_SELECTED) != 0);
	hits = UINT32_C(1) << 6;
	last_hit = iw_folder_band_update(&folder, MK_CONTROL, wp6_band_intersects, &hits);
	IW_TEST_CHECK(ctx, iw_folder_selected_count(&folder) == 5 && (items[2].flags & IW_ITEM_SELECTED) != 0);
	(void)iw_folder_band_end(&folder, last_hit, true);
	IW_TEST_CHECK(ctx, iw_folder_selected_count(&folder) == 4 && (items[6].flags & IW_ITEM_SELECTED) == 0);
	IW_TEST_CHECK(ctx, iw_folder_focus(&folder) == 4 && (items[1].flags & IW_ITEM_ANCHOR) != 0);

	iw_folder_band_begin(&folder);
	last_hit = iw_folder_band_update(&folder, MK_SHIFT, wp6_band_intersects, &hits);
	(void)iw_folder_band_end(&folder, last_hit, false);
	IW_TEST_CHECK(ctx, iw_folder_selected_count(&folder) == 5 && iw_folder_focus(&folder) == 6 &&
	                   (items[6].flags & IW_ITEM_ANCHOR) != 0);

	folder.items = NULL;
	folder.item_count = 0;
	iw_folder_close(&folder);
}

static const iw_test_case iw2x_wp6_folder_cases[] = {
	{"SortKeysMatchTheLegacyListingInBothDirections", wp6_folder_sort_keys_match_the_legacy_listing},
	{"ShiftRangeShrinksAndMarqueeUsesItsSnapshot", wp6_selection_anchor_and_band},
};

const iw_test_suite iw2x_wp6_folder = IW_TEST_SUITE("folder", iw2x_wp6_folder_cases);
