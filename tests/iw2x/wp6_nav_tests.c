/* WP6 navigation checks: the favourites (Settings\CopyToList: an equal entry is replaced, the oldest is dropped past eight, a use moves
   the entry to the end) and the history (ten entries, a repeat of the current entry does nothing, a new entry drops the forward ones,
   and an out-of-range move fails without changing anything), and the rename rules (the template's numbers and the names the shell
   refuses). The rules are the legacy's ViewModelState.h and RenameCopies.h. */

#include "iw_nav.h"
#include "iw_app.h"
#include "iw_rename.h"
#include "iw_settings.h"
#include "iw_test.h"

#include <string.h>
#include <wchar.h>

static void wp6_settings_init(iw_settings* settings)
{
	memset(settings, 0, sizeof *settings);
	iw_arena_init_growable(&settings->strings, 16 * 1024);
}

/* prefix followed by n in decimal, NUL-terminated in text. */
static void wp6_numbered(wchar_t* text, size_t capacity, const wchar_t* prefix, uint32_t n)
{
	iw_wslice storage;
	iw_wbuf buf;
	storage.p = text;
	storage.len = capacity;
	buf = iw_wbuf_make(storage);
	iw_wbuf_add(&buf, iw_wstring_cstr(prefix));
	iw_wbuf_add_u64(&buf, n);
}

static void wp6_add(iw_settings* settings, const wchar_t* path)
{
	(void)iw_nav_favourite_add(settings, iw_wstring_cstr(path));
}

static bool wp6_favourite_is(const iw_settings* settings, size_t index, const wchar_t* text)
{
	return index < settings->favourites.count && iw_wstring_eq(settings->favourites.p[index], iw_wstring_cstr(text));
}

static void wp6_nav_favourite_add_replaces_an_equal_entry(iw_check_ctx* ctx)
{
	iw_settings settings;
	wp6_settings_init(&settings);
	wp6_add(&settings, L"C:\\Pictures\\A");
	wp6_add(&settings, L"C:\\Pictures\\B");
	wp6_add(&settings, L"c:\\pictures\\a");
	IW_TEST_CHECK(ctx, settings.favourites.count == 2);
	IW_TEST_CHECK(ctx, wp6_favourite_is(&settings, 0, L"C:\\Pictures\\B"));
	IW_TEST_CHECK(ctx, wp6_favourite_is(&settings, 1, L"c:\\pictures\\a"));
	iw_arena_free(&settings.strings);
}

static void wp6_nav_favourites_keep_nine_before_the_oldest_goes(iw_check_ctx* ctx)
{
	iw_settings settings;
	uint32_t i;
	wp6_settings_init(&settings);
	for (i = 1; i <= 9; ++i)
	{
		wchar_t path[32];
		wp6_numbered(path, 32, L"C:\\F", i);
		wp6_add(&settings, path);
	}
	IW_TEST_CHECK(ctx, settings.favourites.count == 9);
	IW_TEST_CHECK(ctx, wp6_favourite_is(&settings, 0, L"C:\\F1"));
	wp6_add(&settings, L"C:\\F10");
	IW_TEST_CHECK(ctx, settings.favourites.count == 9);
	IW_TEST_CHECK(ctx, wp6_favourite_is(&settings, 0, L"C:\\F2"));
	IW_TEST_CHECK(ctx, wp6_favourite_is(&settings, 8, L"C:\\F10"));
	iw_arena_free(&settings.strings);
}

static void wp6_nav_favourite_use_moves_the_entry_to_the_end(iw_check_ctx* ctx)
{
	iw_settings settings;
	iw_wstring path = iw_wstring_make(NULL, 0);
	wp6_settings_init(&settings);
	wp6_add(&settings, L"C:\\A");
	wp6_add(&settings, L"C:\\B");
	wp6_add(&settings, L"C:\\C");
	IW_TEST_CHECK(ctx, iw_nav_favourite_use(&settings, 0, &path));
	IW_TEST_CHECK(ctx, iw_wstring_eq(path, iw_wstring_cstr(L"C:\\A")));
	IW_TEST_CHECK(ctx, wp6_favourite_is(&settings, 0, L"C:\\B"));
	IW_TEST_CHECK(ctx, wp6_favourite_is(&settings, 1, L"C:\\C"));
	IW_TEST_CHECK(ctx, wp6_favourite_is(&settings, 2, L"C:\\A"));
	IW_TEST_CHECK(ctx, !iw_nav_favourite_use(&settings, 5, &path));
	iw_arena_free(&settings.strings);
}

static void wp6_nav_history_truncates_forward_entries_and_keeps_ten(iw_check_ctx* ctx)
{
	iw_nav_state nav;
	iw_wstring path = iw_wstring_make(NULL, 0);
	size_t i;
	memset(&nav, 0, sizeof nav);
	iw_arena_init_growable(&nav.arena, 16 * 1024);
	nav.history_pos = -1;
	IW_TEST_CHECK(ctx, !iw_nav_can_back(&nav) && !iw_nav_can_forward(&nav));

	for (i = 1; i <= 12; ++i)
	{
		wchar_t text[32];
		wp6_numbered(text, 32, L"C:\\H", (uint32_t)i);
		IW_TEST_CHECK(ctx, iw_nav_history_add(&nav, iw_wstring_cstr(text)) == IW_OK);
	}
	IW_TEST_CHECK(ctx, nav.history_count == IW_HISTORY_MAX);
	IW_TEST_CHECK(ctx, iw_wstring_eq(nav.history[0], iw_wstring_cstr(L"C:\\H3")));
	IW_TEST_CHECK(ctx, nav.history_pos == (int32_t)IW_HISTORY_MAX - 1);
	IW_TEST_CHECK(ctx, !iw_nav_can_forward(&nav));

	IW_TEST_CHECK(ctx, iw_nav_history_move(&nav, -2, &path));
	IW_TEST_CHECK(ctx, iw_wstring_eq(path, iw_wstring_cstr(L"C:\\H10")));
	IW_TEST_CHECK(ctx, iw_nav_can_forward(&nav));
	IW_TEST_CHECK(ctx, iw_nav_history_add(&nav, iw_wstring_cstr(L"C:\\New")) == IW_OK);
	IW_TEST_CHECK(ctx, nav.history_count == 9);
	IW_TEST_CHECK(ctx, iw_wstring_eq(nav.history[8], iw_wstring_cstr(L"C:\\New")));
	IW_TEST_CHECK(ctx, !iw_nav_can_forward(&nav));
	iw_arena_free(&nav.arena);
}

static void wp6_nav_history_starts_from_zero_initialized_state(iw_check_ctx* ctx)
{
	iw_nav_state nav = {0};
	iw_arena_init_growable(&nav.arena, 4096);
	IW_TEST_CHECK(ctx, iw_nav_history_add(&nav, IW_WSTR("C:\\First")) == IW_OK);
	IW_TEST_CHECK(ctx, nav.history_count == 1 && nav.history_pos == 0);
	IW_TEST_CHECK(ctx, iw_wstring_eq(nav.history[0], IW_WSTR("C:\\First")));
	IW_TEST_CHECK(ctx, !iw_nav_can_back(&nav) && !iw_nav_can_forward(&nav));
	IW_TEST_CHECK(ctx, iw_nav_history_add(&nav, IW_WSTR("C:\\Second")) == IW_OK);
	IW_TEST_CHECK(ctx, nav.history_count == 2 && nav.history_pos == 1);
	iw_wstring path = {0};
	IW_TEST_CHECK(ctx, iw_nav_history_move(&nav, -1, &path));
	IW_TEST_CHECK(ctx, iw_wstring_eq(path, IW_WSTR("C:\\First")));
	IW_TEST_CHECK(ctx, iw_nav_history_add(&nav, IW_WSTR("C:\\Replacement")) == IW_OK);
	IW_TEST_CHECK(ctx, nav.history_count == 2 && !iw_nav_can_forward(&nav));
	iw_arena_free(&nav.arena);
}

static void wp6_nav_application_history_accepts_its_first_folders(iw_check_ctx* ctx)
{
	IW_TEST_CHECK(ctx, app.nav.history_count == 0 && app.nav.history_pos == -1);
	const iw_arena_mark mark = iw_arena_save(&app.nav.arena);
	IW_TEST_CHECK(ctx, iw_nav_history_add(&app.nav, IW_WSTR("C:\\First")) == IW_OK);
	IW_TEST_CHECK(ctx, app.nav.history_count == 1 && app.nav.history_pos == 0);
	IW_TEST_CHECK(ctx, iw_wstring_eq(app.nav.history[0], IW_WSTR("C:\\First")));
	IW_TEST_CHECK(ctx, iw_nav_history_add(&app.nav, IW_WSTR("C:\\Second")) == IW_OK);
	IW_TEST_CHECK(ctx, app.nav.history_count == 2 && app.nav.history_pos == 1);
	iw_wstring previous = {0};
	IW_TEST_CHECK(ctx, iw_nav_history_move(&app.nav, -1, &previous));
	IW_TEST_CHECK(ctx, iw_wstring_eq(previous, IW_WSTR("C:\\First")));
	iw_arena_restore(&app.nav.arena, mark);
	memset(app.nav.history, 0, sizeof app.nav.history);
	app.nav.history_count = 0;
	app.nav.history_pos = -1;
}

static void wp6_nav_history_move_out_of_range_changes_nothing(iw_check_ctx* ctx)
{
	iw_nav_state nav;
	iw_wstring path = iw_wstring_make(NULL, 0);
	memset(&nav, 0, sizeof nav);
	iw_arena_init_growable(&nav.arena, 4096);
	nav.history_pos = -1;
	IW_TEST_CHECK(ctx, iw_nav_history_add(&nav, iw_wstring_cstr(L"C:\\One")) == IW_OK);
	IW_TEST_CHECK(ctx, iw_nav_history_add(&nav, iw_wstring_cstr(L"C:\\One")) == IW_OK);
	IW_TEST_CHECK(ctx, nav.history_count == 1);
	IW_TEST_CHECK(ctx, !iw_nav_history_move(&nav, 1, &path));
	IW_TEST_CHECK(ctx, !iw_nav_history_move(&nav, -1, &path));
	IW_TEST_CHECK(ctx, nav.history_count == 1 && nav.history_pos == 0);
	iw_arena_free(&nav.arena);
}

static void wp6_rename_template_numbers_and_refused_names(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_wstring text;
	iw_arena_init_growable(&arena, 4096);
	text = iw_rename_format(&arena, IW_WSTR("File####"), IW_WSTR("img.jpg"), 7);
	IW_TEST_CHECK(ctx, iw_wstring_eq(text, iw_wstring_cstr(L"File0007")));
	IW_TEST_CHECK(ctx, iw_rename_name_usable(IW_WSTR("photo.jpg")));
	IW_TEST_CHECK(ctx, !iw_rename_name_usable(IW_WSTR("CON")));
	IW_TEST_CHECK(ctx, !iw_rename_name_usable(IW_WSTR("nul.txt")));
	iw_arena_free(&arena);
}

static const iw_test_case iw2x_wp6_nav_cases[] = {
	{"HistoryStartsFromZeroInitializedState", wp6_nav_history_starts_from_zero_initialized_state},
	{"ApplicationHistoryAcceptsItsFirstFolders", wp6_nav_application_history_accepts_its_first_folders},
	{"FavouriteAddReplacesAnEqualEntry", wp6_nav_favourite_add_replaces_an_equal_entry},
	{"FavouritesKeepNineBeforeTheOldestGoes", wp6_nav_favourites_keep_nine_before_the_oldest_goes},
	{"FavouriteUseMovesTheEntryToTheEnd", wp6_nav_favourite_use_moves_the_entry_to_the_end},
	{"HistoryTruncatesForwardEntriesAndKeepsTen", wp6_nav_history_truncates_forward_entries_and_keeps_ten},
	{"HistoryMoveOutOfRangeChangesNothing", wp6_nav_history_move_out_of_range_changes_nothing},
	{"RenameTemplateNumbersAndRefusedNames", wp6_rename_template_numbers_and_refused_names},
};

const iw_test_suite iw2x_wp6_nav = IW_TEST_SUITE("nav", iw2x_wp6_nav_cases);
