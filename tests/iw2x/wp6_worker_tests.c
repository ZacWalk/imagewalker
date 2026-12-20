/* WP6 worker checks: the folder watch gives up on its ninth consecutive failed wait and not before; a viewer request whose completion
   cannot be posted is freed by the loader; a thumbnail pass goes on past an unreadable picture; a search is no longer current once a
   newer one starts; the folder a search is in is read under the folder's lock; the thumbnail pass follows the options the UI thread
   published; and the workers start again after they stopped. The files are made in the run's own folder, the picture copied from the
   folder golden's fixture. */

#include "iw_app.h"
#include "iw_folder.h"
#include "iw_test.h"

#include <process.h>
#include <string.h>
#include <windows.h>

#ifndef IW2X_GOLDEN_DIR
#define IW2X_GOLDEN_DIR "tests/golden/iw2x"
#endif

/* Set while the workers run for this run: the checks start them once, and the restart check starts them again. */
static bool wp6_started;

/* Starts the workers when they are not running; the checks that need them call this first. */
static bool wp6_workers_running(void)
{
	if (!wp6_started) wp6_started = iw_folder_workers_start();
	return wp6_started;
}

/* Writes bytes to a new file at folder\name. False when it cannot be made. */
static bool wp6_write_file(iw_wstring folder, const wchar_t* name, const char* bytes, size_t count)
{
	iw_arena arena;
	iw_wstring full;
	HANDLE file;
	DWORD written = 0;
	bool ok = false;

	iw_arena_init_growable(&arena, 4096);
	full = iw_path_join(&arena, folder, iw_wstring_cstr(name));
	file = CreateFileW(full.p, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file != INVALID_HANDLE_VALUE)
	{
		ok = WriteFile(file, bytes, (DWORD)count, &written, NULL) != FALSE && written == count;
		CloseHandle(file);
	}
	iw_arena_free(&arena);
	return ok;
}

/* Waits, for at most timeout_ms, until every item of the open folder has its thumbnail pass. */
static bool wp6_wait_until_loaded(uint32_t timeout_ms)
{
	const DWORD start = GetTickCount();
	while (iw_folder_percent_loaded(&app.folder) < 100)
	{
		if (GetTickCount() - start > timeout_ms) return false;
		Sleep(10);
	}
	return true;
}

static void wp6_watch_gives_up_on_the_ninth_failed_wait(iw_check_ctx* ctx)
{
	IW_TEST_CHECK(ctx, wp6_workers_running());
	/* Eight failures: the watch carries on, and the next wait is a real one. */
	iw_folder_test_fail_watch_waits(8);
	const ULONGLONG start = GetTickCount64();
	while (iw_folder_test_watch_failures_observed() < 8 && GetTickCount64() - start < 5000) Sleep(1);
	IW_TEST_CHECK_EQ(ctx, iw_folder_test_watch_failures_observed(), 8u);
	IW_TEST_CHECK(ctx, WaitForSingleObject(app.workers.folder_watch.thread, 0) == WAIT_TIMEOUT);
	/* A ninth consecutive failure: the watch gives up and its thread ends. */
	iw_folder_test_fail_watch_waits(9);
	IW_TEST_CHECK(ctx, WaitForSingleObject(app.workers.folder_watch.thread, 5000) == WAIT_OBJECT_0);
	IW_TEST_CHECK_EQ(ctx, iw_folder_test_watch_failures_observed(), 9u);
}

static void wp6_failed_post_releases_the_viewer_request(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_wstring folder;
	iw_wstring path;
	iw_load_request* request = NULL;
	const size_t before = iw_load_requests_live();
	DWORD start;

	IW_TEST_CHECK(ctx, wp6_workers_running());
	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder) == IW_OK);
	IW_TEST_CHECK(ctx, wp6_write_file(folder, L"not-a-picture.png", "not a picture", 13));
	iw_arena_init_growable(&arena, 4096);
	path = iw_path_join(&arena, folder, IW_WSTR("not-a-picture.png"));
	IW_TEST_CHECK(ctx, iw_load_request_create(&request, path, -1, -1, 0, false) == IW_OK);
	iw_arena_free(&arena);
	IW_TEST_CHECK(ctx, iw_load_requests_live() == before + 1);
	iw_loader_show(request);

	/* No frame exists in a check, so the completion's post fails: the loader must free the request itself. */
	start = GetTickCount();
	while (iw_load_requests_live() != before && GetTickCount() - start < 10000) Sleep(10);
	IW_TEST_CHECK(ctx, iw_load_requests_live() == before);
}

static void wp6_thumbnail_pass_goes_on_past_an_unreadable_picture(iw_check_ctx* ctx)
{
	iw_wstring folder;
	iw_error error;
	iw_item item;
	size_t i;
	size_t count;
	bool all_loaded = true;

	IW_TEST_CHECK(ctx, wp6_workers_running());
	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder) == IW_OK);
	IW_TEST_CHECK(ctx, wp6_write_file(folder, L"broken.jpg", "\xff\xd8 broken", 9));
	IW_TEST_CHECK(ctx, wp6_write_file(folder, L"note.txt", "a note", 6));
	IW_TEST_CHECK(ctx, iw_folder_open(&app.folder, folder, &error) == IW_OK);
	IW_TEST_CHECK(ctx, wp6_wait_until_loaded(20000));

	count = iw_folder_count(&app.folder);
	IW_TEST_CHECK(ctx, count == 2);
	for (i = 0; i < count; ++i)
	{
		all_loaded = all_loaded && iw_folder_item(&app.folder, i, &item) && (item.flags & IW_ITEM_LOADED) != 0;
	}
	IW_TEST_CHECK(ctx, all_loaded);
}

static void wp6_stale_search_generation_is_dropped(iw_check_ctx* ctx)
{
	iw_wstring folder;
	iw_error error;
	iw_search_spec spec;
	uint32_t first;

	IW_TEST_CHECK(ctx, wp6_workers_running());
	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder) == IW_OK);
	IW_TEST_CHECK(ctx, iw_folder_open(&app.folder, folder, &error) == IW_OK);
	memset(&spec, 0, sizeof spec);
	IW_TEST_CHECK(ctx, iw_folder_search_begin(&app.folder, IW_SEARCH_CURRENT, &spec, &error) == IW_OK);
	first = app.folder.search_generation;
	IW_TEST_CHECK(ctx, iw_folder_search_begin(&app.folder, IW_SEARCH_CURRENT, &spec, &error) == IW_OK);
	IW_TEST_CHECK(ctx, !iw_folder_search_current(&app.folder, first));
	IW_TEST_CHECK(ctx, iw_folder_search_current(&app.folder, app.folder.search_generation));
	IW_TEST_CHECK(ctx, iw_folder_stop_work(&app.folder));
	IW_TEST_CHECK(ctx, !iw_folder_is_search_mode(&app.folder));
}

/* The search thread's side of the folder check: it holds the folder's lock while it moves on to C:\b, as a search does. */
typedef struct wp6_search_writer
{
	iw_folder_state* folder;
	HANDLE held;
} wp6_search_writer;

static unsigned __stdcall wp6_search_writer_run(void* arg)
{
	wp6_search_writer* writer = arg;
	iw_lock_enter(&writer->folder->lock);
	SetEvent(writer->held);
	Sleep(100);
	(void)iw_folder_search_set_folder(writer->folder, 7, IW_WSTR("C:\\b"));
	iw_lock_leave(&writer->folder->lock);
	return 0;
}

static void wp6_search_folder_is_read_under_the_folder_lock(iw_check_ctx* ctx)
{
	iw_folder_state folder = {0};
	wp6_search_writer writer;
	uintptr_t thread;

	iw_folder_init(&folder);
	folder.search_mode = true;
	folder.search_generation = 7;
	IW_TEST_CHECK(ctx, iw_folder_search_set_folder(&folder, 7, IW_WSTR("C:\\a")));
	writer.folder = &folder;
	writer.held = CreateEventW(NULL, TRUE, FALSE, NULL);
	IW_TEST_CHECK(ctx, writer.held != NULL);
	thread = _beginthreadex(NULL, 0, wp6_search_writer_run, &writer, 0, NULL);
	IW_TEST_CHECK(ctx, thread != 0);
	if (thread != 0)
	{
		/* The read waits for the search to leave the lock, so it sees the folder the search moved on to. */
		IW_TEST_CHECK(ctx, WaitForSingleObject(writer.held, 5000) == WAIT_OBJECT_0);
		IW_TEST_CHECK(ctx, iw_wstring_eq(iw_folder_search_folder(&folder), IW_WSTR("C:\\b")));
		WaitForSingleObject((HANDLE)thread, INFINITE);
		CloseHandle((HANDLE)thread);
	}
	if (writer.held != NULL) CloseHandle(writer.held);
	iw_folder_close(&folder);
}

/* Opens a folder that holds one folder of one picture, waits for the thumbnail pass, and says whether the folder's item took a
   picture of its contents. */
static bool wp6_folder_took_a_picture(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_wstring folder;
	iw_error error;
	iw_item item;
	bool picture = false;

	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder) == IW_OK);
	iw_arena_init_growable(&arena, 4096);
	const iw_wstring source = iw_utf8_to_wide(&arena, iw_string_cstr(IW2X_GOLDEN_DIR "/folder/fixture/pic1.png"));
	const iw_wstring sub = iw_path_join(&arena, folder, IW_WSTR("pictures"));
	const iw_wstring target = iw_path_join(&arena, sub, IW_WSTR("pic1.png"));
	IW_TEST_CHECK(ctx, CreateDirectoryW(sub.p, NULL) != FALSE);
	IW_TEST_CHECK(ctx, source.p != NULL && CopyFileW(source.p, target.p, TRUE) != FALSE);
	IW_TEST_CHECK(ctx, iw_folder_open(&app.folder, folder, &error) == IW_OK);
	IW_TEST_CHECK(ctx, wp6_wait_until_loaded(20000));
	IW_TEST_CHECK(ctx, iw_folder_count(&app.folder) == 1);
	if (iw_folder_item(&app.folder, 0, &item)) picture = (item.flags & IW_ITEM_IMAGE_ICON) != 0;
	iw_arena_free(&arena);
	return picture;
}

/* The thumbnail pass follows the options the UI thread published, never the settings the UI thread writes: a folder takes a
   picture of its contents as the published WalkFolders says, whatever the settings hold. */
static void wp6_thumbnail_pass_reads_the_published_options(iw_check_ctx* ctx)
{
	const bool walk_folders = app.settings.defaults.walk_folders;
	const bool hidden = app.settings.defaults.hidden;

	IW_TEST_CHECK(ctx, wp6_workers_running());
	app.settings.defaults.walk_folders = true;
	iw_folder_workers_set_options(false, hidden);
	IW_TEST_CHECK(ctx, !wp6_folder_took_a_picture(ctx));
	app.settings.defaults.walk_folders = false;
	iw_folder_workers_set_options(true, hidden);
	IW_TEST_CHECK(ctx, wp6_folder_took_a_picture(ctx));
	app.settings.defaults.walk_folders = walk_folders;
	iw_folder_workers_set_options(walk_folders, hidden);
}

static void wp6_workers_start_again_after_they_stop(iw_check_ctx* ctx)
{
	iw_wstring folder;
	iw_error error;

	IW_TEST_CHECK(ctx, wp6_workers_running());
	iw_workers_stop(&app.workers);
	wp6_started = false;
	IW_TEST_CHECK(ctx, !app.workers.ready);
	IW_TEST_CHECK(ctx, wp6_workers_running());
	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder) == IW_OK);
	IW_TEST_CHECK(ctx, wp6_write_file(folder, L"again.txt", "again", 5));
	IW_TEST_CHECK(ctx, iw_folder_open(&app.folder, folder, &error) == IW_OK);
	IW_TEST_CHECK(ctx, wp6_wait_until_loaded(20000));
}

static const iw_test_case iw2x_wp6_workers_cases[] = {
	{"WatchGivesUpOnTheNinthFailedWait", wp6_watch_gives_up_on_the_ninth_failed_wait},
	{"FailedPostReleasesTheViewerRequest", wp6_failed_post_releases_the_viewer_request},
	{"ThumbnailPassGoesOnPastAnUnreadablePicture", wp6_thumbnail_pass_goes_on_past_an_unreadable_picture},
	{"StaleSearchGenerationIsDropped", wp6_stale_search_generation_is_dropped},
	{"SearchFolderIsReadUnderTheFolderLock", wp6_search_folder_is_read_under_the_folder_lock},
	{"ThumbnailPassReadsThePublishedOptions", wp6_thumbnail_pass_reads_the_published_options},
	{"WorkersStartAgainAfterTheyStop", wp6_workers_start_again_after_they_stop},
};

const iw_test_suite iw2x_wp6_workers = IW_TEST_SUITE("workers", iw2x_wp6_workers_cases);
