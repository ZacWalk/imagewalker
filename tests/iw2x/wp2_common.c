/* ImageWalker 2.0, 2.2 and 2.3 in C: the system services' in-app cases, the thirteen of the legacy commontests.h that WP2
   owns, run by /test under the legacy names. The checks are the legacy's. Two differences follow from the C port: the
   ini cases write to a file of the run's own (the legacy wrote the section into the application's settings file), and the
   worker cases use the work queue's own failure logging where the C++ code threw an exception. */

#include "iw_test.h"

#include "iw_base.h"
#include "iw_cursor.h"
#include "iw_file.h"
#include "iw_rect.h"
#include "iw_sys.h"
#include "iw_text.h"
#include "iw_work.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <windows.h>

/* A string made of x followed by y, NUL-terminated in a. */
static iw_wstring join_text(iw_arena* a, iw_wstring x, iw_wstring y)
{
	wchar_t* p = iw_arena_array(a, x.len + y.len + 1, sizeof(wchar_t), _Alignof(wchar_t));
	if (p == NULL) return iw_wstring_make(L"", 0);
	if (x.len != 0) memcpy(p, x.p, x.len * sizeof(wchar_t));
	if (y.len != 0) memcpy(p + x.len, y.p, y.len * sizeof(wchar_t));
	p[x.len + y.len] = 0;
	return iw_wstring_make(p, x.len + y.len);
}

static bool has_char(iw_wstring s, wchar_t c)
{
	for (size_t i = 0; i < s.len; ++i)
	{
		if (s.p[i] == c) return true;
	}
	return false;
}

/* A file of the run's own, for the ini cases: its path, in a, is the run's folder joined with leaf. */
static iw_wstring case_file(iw_arena* a, iw_wstring leaf)
{
	iw_wstring folder = {NULL, 0};
	if (iw_test_temp_folder(&folder) != IW_OK) return folder;
	return iw_path_join(a, folder, leaf);
}

/* ---- The help file ---------------------------------------------------------------------------------------------------- */

static void help_is_embedded_and_written_out_unmarked(iw_check_ctx* ctx)
{
	/* A help file extracted from a downloaded zip shows blank pages, so every executable carries its own and opens a copy
	   it wrote itself. */
	iw_wstring folder = {0};
	const bool owned = iw_test_temp_folder(&folder) == IW_OK;
	IW_TEST_CHECK(ctx, owned);
	if (!owned) return;
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	const iw_wstring path = iw_help_prepare_in(folder, &a);
	IW_TEST_CHECK(ctx, path.len != 0);
	if (path.len != 0)
	{
		IW_TEST_CHECK(ctx, iw_wstring_eq(iw_path_parent(path), folder));
		uint8_t signature[4] = {0};
		DWORD read = 0;
		const HANDLE file = CreateFileW(path.p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
		                                FILE_ATTRIBUTE_NORMAL, NULL);
		IW_TEST_CHECK(ctx, file != INVALID_HANDLE_VALUE);
		if (file != INVALID_HANDLE_VALUE)
		{
			IW_TEST_CHECK(ctx, ReadFile(file, signature, sizeof signature, &read, NULL) && read == sizeof signature);
			CloseHandle(file);
		}
		IW_TEST_CHECK(ctx, memcmp(signature, "ITSF", sizeof signature) == 0);
		const iw_wstring zone = join_text(&a, path, IW_WSTR(":Zone.Identifier"));
		IW_TEST_CHECK(ctx, GetFileAttributesW(zone.p) == INVALID_FILE_ATTRIBUTES);
		IW_TEST_CHECK(ctx, iw_wstring_eq(iw_help_prepare_in(folder, &a), path));
	}
	iw_arena_free(&a);
}

/* ---- Rectangles ------------------------------------------------------------------------------------------------------- */

static void rectangle_intersection_uses_only_the_shared_area(iw_check_ctx* ctx)
{
	RECT result;
	memset(&result, 0, sizeof result);
	const RECT a = {0, 0, 10, 10};
	const RECT overlapping = {5, 6, 15, 16};
	IW_TEST_CHECK(ctx, iw_rect_intersect(&result, a, overlapping));
	IW_TEST_CHECK(ctx, result.left == 5 && result.top == 6 && result.right == 10 && result.bottom == 10);

	const RECT apart = {12, 14, 15, 17};
	IW_TEST_CHECK(ctx, !iw_rect_intersect(&result, a, apart));
	IW_TEST_CHECK(ctx, iw_rect_is_empty(result));
	IW_TEST_CHECK(ctx, result.right >= result.left && result.bottom >= result.top);

	const RECT touching = {10, 2, 14, 6};
	IW_TEST_CHECK(ctx, !iw_rect_intersect(&result, a, touching));
	IW_TEST_CHECK(ctx, iw_rect_is_empty(result));

	const RECT negative = {0, 0, -1, 4};
	IW_TEST_CHECK(ctx, iw_rect_is_empty(negative));
}

/* ---- The cursor ------------------------------------------------------------------------------------------------------- */

static void cursor_auto_hide_stays_inside_its_own_window(iw_check_ctx* ctx)
{
	/* Never a real window, so nothing is sent and nothing outside this test can be affected: which is the point of the
	   WM_SETCURSOR approach. */
	const HWND window = (HWND)(uintptr_t)0x1234;
	const WPARAM self = (WPARAM)(uintptr_t)window;
	const LPARAM client = MAKELPARAM(HTCLIENT, WM_MOUSEMOVE);
	const LPARAM caption = MAKELPARAM(HTCAPTION, WM_MOUSEMOVE);

	/* An idle period no session can reach, so "not idle enough yet" is testable. */
	const uint32_t never = 0xFFFFFFFF;

	iw_cursor_hide hide;
	hide.hidden = false;

	IW_TEST_CHECK(ctx, !iw_cursor_is_hidden(&hide));
	IW_TEST_CHECK(ctx, !iw_cursor_on_set_cursor(&hide, window, self, client));

	IW_TEST_CHECK(ctx, !iw_cursor_update(&hide, window, false, 0));
	IW_TEST_CHECK(ctx, !iw_cursor_is_hidden(&hide));
	IW_TEST_CHECK(ctx, !iw_cursor_update(&hide, window, true, never));
	IW_TEST_CHECK(ctx, !iw_cursor_is_hidden(&hide));

	IW_TEST_CHECK(ctx, iw_cursor_update(&hide, window, true, 0));
	IW_TEST_CHECK(ctx, iw_cursor_is_hidden(&hide));
	IW_TEST_CHECK(ctx, !iw_cursor_update(&hide, window, true, 0));

	/* Hidden, but only ever over our own client area. */
	IW_TEST_CHECK(ctx, iw_cursor_on_set_cursor(&hide, window, self, client));
	IW_TEST_CHECK(ctx, !iw_cursor_on_set_cursor(&hide, window, self, caption));
	IW_TEST_CHECK(ctx, !iw_cursor_on_set_cursor(&hide, window, 0, client));

	IW_TEST_CHECK(ctx, iw_cursor_show(&hide, window));
	IW_TEST_CHECK(ctx, !iw_cursor_is_hidden(&hide));
	IW_TEST_CHECK(ctx, !iw_cursor_on_set_cursor(&hide, window, self, client));

	/* Turning hiding off puts it back with nobody having to move the mouse. */
	IW_TEST_CHECK(ctx, iw_cursor_update(&hide, window, true, 0));
	IW_TEST_CHECK(ctx, iw_cursor_update(&hide, window, false, 0));
	IW_TEST_CHECK(ctx, !iw_cursor_is_hidden(&hide));
}

/* ---- Paths of the application ----------------------------------------------------------------------------------------- */

static void app_paths_derive_from_the_executable(iw_check_ctx* ctx)
{
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	const iw_wstring full = iw_module_path(&a);
	const iw_wstring dir = iw_module_dir(&a);
	const iw_wstring stem = iw_module_stem(&a);

	IW_TEST_CHECK(ctx, stem.len != 0);
	IW_TEST_CHECK(ctx, !has_char(stem, L'.') && !has_char(stem, L'\\'));
	IW_TEST_CHECK(ctx, dir.len != 0 && dir.p[dir.len - 1] != L'\\');
	IW_TEST_CHECK(ctx, iw_wstring_eq(iw_path_parent(full), dir));
	IW_TEST_CHECK(ctx, iw_wstring_eq(iw_path_stem(full), stem));
	IW_TEST_CHECK(ctx, iw_wstring_eq_ci(iw_path_extension(full), IW_WSTR(".exe")));

	const iw_wstring ini = iw_path_join(&a, dir, join_text(&a, stem, IW_WSTR(".ini")));
	IW_TEST_CHECK(ctx, iw_wstring_eq(iw_path_parent(ini), dir));
	IW_TEST_CHECK(ctx, iw_wstring_eq(iw_path_file_name(ini), join_text(&a, stem, IW_WSTR(".ini"))));
	iw_arena_free(&a);
}

/* ---- The ini file ------------------------------------------------------------------------------------------------------ */

static void ini_round_trips_every_value_type(iw_check_ctx* ctx)
{
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	const iw_wstring path = case_file(&a, IW_WSTR("round-trip.ini"));
	IW_TEST_CHECK(ctx, path.len != 0);
	const iw_wstring section = IW_WSTR("TestScratch");
	if (path.len != 0)
	{
		iw_ini_write_string(path, section, IW_WSTR("text"), IW_WSTR("hello world"));
		IW_TEST_CHECK(ctx, iw_wstring_eq(iw_ini_read_string(&a, path, section, IW_WSTR("text"), IW_WSTR("")),
		                                 IW_WSTR("hello world")));

		iw_ini_write_dword(path, section, IW_WSTR("dword"), 0xDEADBEEF);
		IW_TEST_CHECK(ctx, iw_ini_read_dword(path, section, IW_WSTR("dword"), 0) == 0xDEADBEEF);

		iw_ini_write_int(path, section, IW_WSTR("negative"), -12345);
		IW_TEST_CHECK(ctx, iw_ini_read_int(path, section, IW_WSTR("negative"), 0) == -12345);

		iw_ini_write_bool(path, section, IW_WSTR("flag"), true);
		IW_TEST_CHECK(ctx, iw_ini_read_bool(path, section, IW_WSTR("flag"), false));

		const uint8_t blob[5] = {0x00, 0x01, 0x7F, 0x80, 0xFF};
		iw_ini_write_binary(path, section, IW_WSTR("blob"), iw_view_u8_make(blob, sizeof blob));
		uint8_t readback[5];
		memset(readback, 0, sizeof readback);
		IW_TEST_CHECK(ctx,
		              iw_ini_read_binary(path, section, IW_WSTR("blob"), iw_slice_u8_make(readback, sizeof readback)));
		IW_TEST_CHECK(ctx, memcmp(readback, blob, sizeof blob) == 0);

		iw_ini_delete_section(path, section);
		IW_TEST_CHECK(ctx, !iw_ini_has_key(path, section, IW_WSTR("dword")));
	}
	iw_arena_free(&a);
}

static void ini_distinguishes_missing_from_empty(iw_check_ctx* ctx)
{
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	const iw_wstring path = case_file(&a, IW_WSTR("missing-empty.ini"));
	IW_TEST_CHECK(ctx, path.len != 0);
	const iw_wstring section = IW_WSTR("TestScratch");
	if (path.len != 0)
	{
		iw_ini_delete_section(path, section);

		iw_wstring text = IW_WSTR("untouched");
		IW_TEST_CHECK(ctx, !iw_ini_read_text(&a, path, section, IW_WSTR("absent"), &text));

		iw_ini_write_string(path, section, IW_WSTR("present"), IW_WSTR(""));
		IW_TEST_CHECK(ctx, iw_ini_read_text(&a, path, section, IW_WSTR("present"), &text));
		IW_TEST_CHECK(ctx, text.len == 0);

		iw_ini_delete_section(path, section);
	}
	iw_arena_free(&a);
}

static void ini_section_path_nests(iw_check_ctx* ctx)
{
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	IW_TEST_CHECK(ctx, iw_wstring_eq(iw_ini_section_join(&a, IW_WSTR(""), IW_WSTR("Toolbar")), IW_WSTR("Toolbar")));
	IW_TEST_CHECK(ctx, iw_wstring_eq(iw_ini_section_join(&a, IW_WSTR("Settings"), IW_WSTR("")), IW_WSTR("Settings")));
	IW_TEST_CHECK(ctx, iw_wstring_eq(iw_ini_section_join(&a, IW_WSTR("Settings"), IW_WSTR("Toolbar")),
	                                 IW_WSTR("Settings\\Toolbar")));
	iw_arena_free(&a);
}

/* ---- Work queues and workers ------------------------------------------------------------------------------------------ */

/* An item that counts its work and its completion. The counters are read after the queue or worker has finished with
   the item, so the volatile reads need no more than that. */
typedef struct counted_item
{
	iw_work_item item;
	volatile LONG worked;
	volatile LONG completed;
	HANDLE signal;         /* set when the work runs, or null */
	iw_status work_status; /* what the work returns */
	iw_status complete_status;
} counted_item;

static iw_status counted_work(iw_work_item* item)
{
	counted_item* c = item->ctx;
	InterlockedIncrement(&c->worked);
	if (c->signal != NULL) SetEvent(c->signal);
	return c->work_status;
}

static iw_status counted_complete(iw_work_item* item)
{
	counted_item* c = item->ctx;
	InterlockedIncrement(&c->completed);
	return c->complete_status;
}

static void counted_init(counted_item* c, iw_status work_status, iw_status complete_status, HANDLE signal)
{
	memset(c, 0, sizeof *c);
	c->item.work = counted_work;
	c->item.complete = counted_complete;
	c->item.ctx = c;
	c->work_status = work_status;
	c->complete_status = complete_status;
	c->signal = signal;
}

static void work_queue_signals_while_it_has_items(iw_check_ctx* ctx)
{
	iw_work_queue queue;
	IW_TEST_CHECK(ctx, iw_work_queue_init(&queue, NULL));
	iw_work_item first;
	iw_work_item second;
	memset(&first, 0, sizeof first);
	memset(&second, 0, sizeof second);
	const HANDLE ready = iw_work_queue_handle(&queue);

	IW_TEST_CHECK(ctx, WaitForSingleObject(ready, 0) == WAIT_TIMEOUT);
	IW_TEST_CHECK(ctx, iw_work_queue_pop(&queue) == NULL);

	IW_TEST_CHECK(ctx, iw_work_queue_push(&queue, &first));
	IW_TEST_CHECK(ctx, iw_work_queue_push(&queue, &second));
	IW_TEST_CHECK(ctx, iw_work_queue_size(&queue) == 2);
	IW_TEST_CHECK(ctx, WaitForSingleObject(ready, 0) == WAIT_OBJECT_0);

	IW_TEST_CHECK(ctx, iw_work_queue_pop(&queue) == &first);
	IW_TEST_CHECK(ctx, WaitForSingleObject(ready, 0) == WAIT_OBJECT_0);
	IW_TEST_CHECK(ctx, iw_work_queue_pop(&queue) == &second);
	IW_TEST_CHECK(ctx, WaitForSingleObject(ready, 0) == WAIT_TIMEOUT);

	iw_work_queue_free(&queue);
}

static void work_queue_close_releases_waiters_and_drops_items(iw_check_ctx* ctx)
{
	iw_work_queue queue;
	IW_TEST_CHECK(ctx, iw_work_queue_init(&queue, NULL));
	iw_work_item queued;
	iw_work_item late;
	memset(&queued, 0, sizeof queued);
	memset(&late, 0, sizeof late);

	IW_TEST_CHECK(ctx, iw_work_queue_push(&queue, &queued));
	iw_work_queue_close(&queue);

	IW_TEST_CHECK(ctx, iw_work_queue_closed(&queue));
	IW_TEST_CHECK(ctx, iw_work_queue_size(&queue) == 0);
	IW_TEST_CHECK(ctx, !iw_work_queue_push(&queue, &late));

	/* Take must return rather than block, and the event must stay signalled so a second waiter is released too. That is
	   the whole stop protocol. */
	IW_TEST_CHECK(ctx, iw_work_queue_take(&queue) == NULL);
	IW_TEST_CHECK(ctx, WaitForSingleObject(iw_work_queue_handle(&queue), 0) == WAIT_OBJECT_0);

	iw_work_queue_free(&queue);
}

static void worker_thread_runs_work_then_hands_back_for_completion(iw_check_ctx* ctx)
{
	iw_work_queue ui;
	IW_TEST_CHECK(ctx, iw_work_queue_init(&ui, NULL));
	counted_item job;
	counted_init(&job, IW_OK, IW_OK, NULL);

	iw_worker worker;
	IW_TEST_CHECK(ctx, iw_worker_start(&worker, NULL, &ui, THREAD_PRIORITY_NORMAL) == IW_OK);
	IW_TEST_CHECK(ctx, iw_worker_post(&worker, &job.item));

	IW_TEST_CHECK(ctx, WaitForSingleObject(iw_work_queue_handle(&ui), 5000) == WAIT_OBJECT_0);
	iw_work_queue_drain(&ui);

	IW_TEST_CHECK(ctx, job.worked == 1);
	IW_TEST_CHECK(ctx, job.completed == 1);

	iw_worker_stop(&worker);
	iw_work_queue_free(&ui);
}

static void dispatch_queue_skips_items_whose_owner_has_gone(iw_check_ctx* ctx)
{
	iw_work_queue ui;
	IW_TEST_CHECK(ctx, iw_work_queue_init(&ui, NULL));
	counted_item orphan;
	counted_item ownerless;
	counted_init(&orphan, IW_OK, IW_OK, NULL);
	counted_init(&ownerless, IW_OK, IW_OK, NULL);

	iw_flag gone;
	gone.value = 0;
	iw_flag_set(&gone, true);
	orphan.item.owner_gone = &gone;

	IW_TEST_CHECK(ctx, iw_work_queue_push(&ui, &orphan.item));
	IW_TEST_CHECK(ctx, iw_work_queue_push(&ui, &ownerless.item));
	iw_work_queue_drain(&ui);

	IW_TEST_CHECK(ctx, orphan.completed == 0);
	IW_TEST_CHECK(ctx, ownerless.completed == 1);

	iw_work_queue_free(&ui);
}

static void worker_failures_are_logged_and_do_not_retire_the_worker(iw_check_ctx* ctx)
{
	iw_log_state log;
	memset(&log, 0, sizeof log);
	iw_log_init(&log);
	const uint32_t errors_before = log.errors;
	iw_work_queue ui;
	IW_TEST_CHECK(ctx, iw_work_queue_init(&ui, &log));

	const HANDLE finished = CreateEventW(NULL, TRUE, FALSE, NULL);
	IW_TEST_CHECK(ctx, finished != NULL);
	if (finished != NULL)
	{
		counted_item failed;
		counted_item next;
		counted_init(&failed, IW_FAILED, IW_OK, NULL);
		counted_init(&next, IW_OK, IW_OK, finished);

		iw_worker worker;
		const bool started = iw_worker_start(&worker, &log, &ui, THREAD_PRIORITY_NORMAL) == IW_OK;
		IW_TEST_CHECK(ctx, started);
		if (started)
		{
			IW_TEST_CHECK(ctx, iw_worker_post(&worker, &failed.item));
			IW_TEST_CHECK(ctx, iw_worker_post(&worker, &next.item));
			IW_TEST_CHECK(ctx, WaitForSingleObject(finished, 5000) == WAIT_OBJECT_0);
		}
		iw_worker_stop(&worker);
		CloseHandle(finished);
		iw_work_queue_drain(&ui);

		IW_TEST_CHECK(ctx, failed.completed == 1);
		IW_TEST_CHECK(ctx, next.worked == 1);
		IW_TEST_CHECK(ctx, next.completed == 1);
		IW_TEST_CHECK(ctx, log.errors == errors_before + 1);
	}
	iw_work_queue_free(&ui);
}

static void dispatch_failures_are_logged_and_do_not_drop_later_completions(iw_check_ctx* ctx)
{
	iw_log_state log;
	memset(&log, 0, sizeof log);
	iw_log_init(&log);
	const uint32_t errors_before = log.errors;
	iw_work_queue queue;
	IW_TEST_CHECK(ctx, iw_work_queue_init(&queue, &log));

	counted_item failed;
	counted_item next;
	counted_init(&failed, IW_OK, IW_FAILED, NULL);
	counted_init(&next, IW_OK, IW_OK, NULL);
	IW_TEST_CHECK(ctx, iw_work_queue_push(&queue, &failed.item));
	IW_TEST_CHECK(ctx, iw_work_queue_push(&queue, &next.item));
	iw_work_queue_drain(&queue);

	IW_TEST_CHECK(ctx, next.completed == 1);
	IW_TEST_CHECK(ctx, iw_work_queue_size(&queue) == 0);
	IW_TEST_CHECK(ctx, log.errors == errors_before + 1);

	iw_work_queue_free(&queue);
}

static const iw_test_case wp2_common_cases[] = {
	{"HelpIsEmbeddedAndWrittenOutUnmarked", help_is_embedded_and_written_out_unmarked},
	{"FloatingRectangleIntersectionUsesOnlyTheSharedArea", rectangle_intersection_uses_only_the_shared_area},
	{"CursorAutoHideStaysInsideItsOwnWindow", cursor_auto_hide_stays_inside_its_own_window},
	{"AppPathsDeriveFromTheExecutable", app_paths_derive_from_the_executable},
	{"IniRoundTripsEveryValueType", ini_round_trips_every_value_type},
	{"IniDistinguishesMissingFromEmpty", ini_distinguishes_missing_from_empty},
	{"IniSectionPathNests", ini_section_path_nests},
	{"WorkQueueSignalsWhileItHasItems", work_queue_signals_while_it_has_items},
	{"WorkQueueCloseReleasesWaitersAndDropsItems", work_queue_close_releases_waiters_and_drops_items},
	{"WorkerThreadRunsWorkThenHandsBackForCompletion", worker_thread_runs_work_then_hands_back_for_completion},
	{"DispatchQueueSkipsItemsWhoseOwnerHasGone", dispatch_queue_skips_items_whose_owner_has_gone},
	{"WorkerExceptionsAreLoggedAndDoNotRetireTheWorker", worker_failures_are_logged_and_do_not_retire_the_worker},
	{"DispatchExceptionsAreLoggedAndDoNotDropLaterCompletions",
     dispatch_failures_are_logged_and_do_not_drop_later_completions},
};

const iw_test_suite iw2x_wp2_common = IW_TEST_SUITE("common", wp2_common_cases);
