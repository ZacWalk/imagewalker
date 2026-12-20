/* WP5 document checks: the save policy (a clean save, a changed file, a missing stamp, an existing Save As destination and
   an in-place save that keeps the original) through real files in the run's folder, and the undo history (depth, action
   names and the round trip). The messages are the legacy's. */

#include "iw_codec.h"
#include "iw_doc.h"
#include "iw_test.h"

#include <string.h>
#include <wchar.h>

static iw_progress wp5_doc_progress(void)
{
	iw_progress progress;

	memset(&progress, 0, sizeof progress);
	return progress;
}

static iw_codec_settings wp5_doc_settings(void)
{
	iw_codec_settings settings;

	memset(&settings, 0, sizeof settings);
	settings.quality = 75;
	return settings;
}

/* A 4 by 3 picture whose first pixel carries value in its red byte, so a test can tell which picture it holds. */
static iw_status wp5_doc_image(iw_image* image, uint32_t value)
{
	iw_page page;
	uint32_t line[4];
	int32_t x, y;
	iw_status status;

	iw_image_init(image);
	status = iw_page_alloc(&image->arena, IW_PF_32_ALPHA, 0, 0, 4, 3, &page);
	if (status != IW_OK) return status;
	for (y = 0; y < 3; ++y)
	{
		for (x = 0; x < 4; ++x) line[x] = iw_word(200, (uint32_t)(y * 40), (uint32_t)(x * 50), 255);
		if (y == 0) line[0] = iw_word(value, value, value, 255);
		iw_page_set_line(&page, y, 0, 4, line);
	}
	image->width = 4;
	image->height = 3;
	image->original_width = 4;
	image->original_height = 3;
	image->x_pels_per_meter = 2834;
	image->y_pels_per_meter = 2834;
	return iw_image_append_page(image, &page);
}

/* The red byte of the first pixel of image: the value wp5_doc_image gave it. */
static uint32_t wp5_doc_first_value(const iw_image* image)
{
	uint32_t word = 0;

	iw_page_get_line(&image->pages[0], 0, 0, 1, &word);
	return iw_b0(word);
}

/* Saves image as a new file at path, through a temporary and the commit that publishes it. */
static bool wp5_doc_save_new(const iw_image* image, iw_wstring path)
{
	const iw_loader* loader = iw_loader_find(IW_WSTR("png"));
	iw_codec_settings settings = wp5_doc_settings();
	iw_file_temp temp;
	iw_error error;
	iw_status status;

	memset(&temp, 0, sizeof temp);
	memset(&error, 0, sizeof error);
	if (loader == NULL || iw_file_temp_create(&temp, path, IW_WSTR(".iw-output-"), true) != IW_OK) return false;
	status = iw_save_image(image, loader, &settings, &temp, wp5_doc_progress(), &error);
	if (status != IW_OK)
	{
		iw_file_temp_abort(&temp);
		return false;
	}
	return iw_file_temp_commit(&temp, wp5_doc_progress()) == IW_OK;
}

/* Appends bytes to an existing file, so its stamp no longer matches the one taken when it was read. */
static bool wp5_doc_append(iw_wstring path)
{
	HANDLE file = CreateFileW(path.p, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	DWORD written = 0;
	const char tail[] = "changed";
	bool ok = false;

	if (file == INVALID_HANDLE_VALUE) return false;
	if (SetFilePointer(file, 0, NULL, FILE_END) != INVALID_SET_FILE_POINTER)
		ok = WriteFile(file, tail, (DWORD)sizeof tail, &written, NULL) && written == sizeof tail;
	CloseHandle(file);
	return ok;
}

static bool wp5_doc_exists(iw_wstring path)
{
	return GetFileAttributesW(path.p) != INVALID_FILE_ATTRIBUTES;
}

/* Whether a text is the wide string expected. */
static bool wp5_doc_wide_equal(iw_wstring text, const wchar_t* expected)
{
	const size_t n = wcslen(expected);

	return text.len == n && (n == 0 || memcmp(text.p, expected, n * sizeof(wchar_t)) == 0);
}

/* The first pixel's red byte of the picture the file at path holds, or 0xFFFFFFFF when it cannot be read. */
static uint32_t wp5_doc_file_value(iw_wstring path)
{
	iw_image image;
	iw_error error;
	uint32_t value = 0xFFFFFFFFu;

	iw_image_init(&image);
	memset(&error, 0, sizeof error);
	if (iw_load_file(path, NULL, wp5_doc_progress(), &image, &error) == IW_OK && image.page_count != 0)
		value = wp5_doc_first_value(&image);
	iw_image_free(&image);
	return value;
}

/* Copies a wide path into arena with its terminating NUL, for the Win32 calls that take one. */
static wchar_t* wp5_doc_wide_z(iw_arena* arena, iw_wstring text)
{
	wchar_t* z = iw_arena_alloc(arena, (text.len + 1) * sizeof(wchar_t), sizeof(wchar_t));

	if (z == NULL) return NULL;
	if (text.len != 0) memcpy(z, text.p, text.len * sizeof(wchar_t));
	z[text.len] = L'\0';
	return z;
}

/* Saves a picture whose first pixel is value over path, through a replacing temporary and its commit. When doomed, the
   temporary is marked for deletion through its own handle before the commit: its publish is then refused after the original
   has been moved aside, which is the failure the commit must undo. The temporary's path is copied into arena for the caller. */
static iw_status wp5_doc_replace_file(iw_arena* arena, iw_wstring path, uint32_t value, bool doomed,
                                      wchar_t** temp_path)
{
	const iw_loader* loader = iw_loader_find(IW_WSTR("png"));
	iw_codec_settings settings = wp5_doc_settings();
	iw_file_stamp stamp;
	iw_file_temp temp;
	iw_image image;
	iw_error error;
	iw_status status;
	FILE_DISPOSITION_INFO disposition;

	memset(&temp, 0, sizeof temp);
	memset(&error, 0, sizeof error);
	*temp_path = NULL;
	if (loader == NULL) return IW_UNSUPPORTED;
	status = iw_file_stamp_take(&stamp, path, true);
	if (status != IW_OK) return status;
	status = iw_file_temp_create_replacing(&temp, path, &stamp);
	if (status != IW_OK) return status;
	status = wp5_doc_image(&image, value);
	if (status == IW_OK) status = iw_save_image(&image, loader, &settings, &temp, wp5_doc_progress(), &error);
	iw_image_free(&image);
	if (status != IW_OK)
	{
		iw_file_temp_abort(&temp);
		return status;
	}
	*temp_path = wp5_doc_wide_z(arena, temp.temp_path);
	if (doomed)
	{
		disposition.DeleteFile = TRUE;
		if (!SetFileInformationByHandle(temp.file, FileDispositionInfo, &disposition, sizeof disposition))
		{
			iw_file_temp_abort(&temp);
			return IW_FAILED;
		}
	}
	return iw_file_temp_commit(&temp, wp5_doc_progress());
}

/* A publish that fails after the original was moved aside puts the original back: the file keeps its picture, no backup is
   left and the temporary is gone. The same replacement with nothing in the way publishes, and keeps the original as
   <stem>-original<ext>. */
static void wp5_doc_publish_failure_restores_the_original(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_wstring folder, path, backup;
	iw_image image;
	wchar_t* temp_path = NULL;

	iw_arena_init_growable(&arena, 4096);
	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder) == IW_OK);
	path = iw_path_join(&arena, folder, IW_WSTR("wp5-publish.png"));
	backup = iw_path_join(&arena, folder, IW_WSTR("wp5-publish-original.png"));
	IW_TEST_CHECK(ctx, wp5_doc_image(&image, 61) == IW_OK);
	IW_TEST_CHECK(ctx, wp5_doc_save_new(&image, path));
	iw_image_free(&image);

	IW_TEST_CHECK(ctx, wp5_doc_replace_file(&arena, path, 62, true, &temp_path) != IW_OK);
	IW_TEST_CHECK(ctx, !wp5_doc_exists(backup));
	IW_TEST_CHECK(ctx, wp5_doc_file_value(path) == 61);
	IW_TEST_CHECK(ctx, temp_path != NULL && !wp5_doc_exists(iw_wstring_make(temp_path, wcslen(temp_path))));

	IW_TEST_CHECK(ctx, wp5_doc_replace_file(&arena, path, 63, false, &temp_path) == IW_OK);
	IW_TEST_CHECK(ctx, wp5_doc_exists(backup));
	IW_TEST_CHECK(ctx, wp5_doc_file_value(path) == 63);
	iw_arena_free(&arena);
}

/* Reads path as a picture, opens it in doc (with the stamp taken when it was read, if asked), and makes it dirty with an
   edit whose first pixel carries value. */
static iw_status wp5_doc_open_edited(iw_doc_state* doc, iw_wstring path, iw_error* error, bool with_stamp,
                                     uint32_t value)
{
	iw_image loaded, edit;
	iw_file_stamp stamp;
	iw_status status;

	iw_image_init(&loaded);
	status = iw_load_file(path, NULL, wp5_doc_progress(), &loaded, error);
	if (status != IW_OK) return status;
	if (with_stamp)
	{
		status = iw_file_stamp_take(&stamp, path, true);
		if (status != IW_OK) return status;
	}
	status = iw_doc_open(doc, path, with_stamp ? &stamp : NULL, &loaded, error);
	if (status != IW_OK) return status;
	status = wp5_doc_image(&edit, value);
	if (status != IW_OK) return status;
	return iw_doc_set_with_history(doc, &edit, IW_WSTR("Edit"), error);
}

/* A clean document has nothing to save: the save is cancelled silently, and nothing is written. */
static void wp5_doc_clean_save_is_cancelled(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_wstring folder, path;
	iw_image image;
	iw_doc_state doc;
	iw_error error;
	iw_codec_settings settings = wp5_doc_settings();
	iw_file_stamp stamp;

	memset(&doc, 0, sizeof doc);
	memset(&error, 0, sizeof error);
	iw_arena_init_growable(&arena, 4096);
	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder) == IW_OK);
	path = iw_path_join(&arena, folder, IW_WSTR("wp5-clean.png"));
	IW_TEST_CHECK(ctx, wp5_doc_image(&image, 11) == IW_OK);
	IW_TEST_CHECK(ctx, wp5_doc_save_new(&image, path));
	iw_image_free(&image);
	iw_image_init(&image);
	IW_TEST_CHECK(ctx, iw_load_file(path, NULL, wp5_doc_progress(), &image, &error) == IW_OK);
	IW_TEST_CHECK(ctx, iw_file_stamp_take(&stamp, path, true) == IW_OK);
	IW_TEST_CHECK(ctx, iw_doc_open(&doc, path, &stamp, &image, &error) == IW_OK);
	IW_TEST_CHECK(ctx, iw_doc_save(&doc, &settings, wp5_doc_progress(), &error) == IW_CANCELLED);
	IW_TEST_CHECK(ctx, error.text[0] == '\0');
	iw_doc_close(&doc);
	iw_arena_free(&arena);
}

/* A file that changed after it was read refuses the save, with the legacy's words. */
static void wp5_doc_changed_file_refuses_the_save(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_wstring folder, path;
	iw_image image;
	iw_doc_state doc;
	iw_error error;
	iw_codec_settings settings = wp5_doc_settings();

	memset(&doc, 0, sizeof doc);
	memset(&error, 0, sizeof error);
	iw_arena_init_growable(&arena, 4096);
	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder) == IW_OK);
	path = iw_path_join(&arena, folder, IW_WSTR("wp5-changed.png"));
	IW_TEST_CHECK(ctx, wp5_doc_image(&image, 21) == IW_OK);
	IW_TEST_CHECK(ctx, wp5_doc_save_new(&image, path));
	iw_image_free(&image);
	IW_TEST_CHECK(ctx, wp5_doc_open_edited(&doc, path, &error, true, 22) == IW_OK);
	IW_TEST_CHECK(ctx, wp5_doc_append(path));
	IW_TEST_CHECK(ctx, iw_doc_save(&doc, &settings, wp5_doc_progress(), &error) == IW_CHANGED);
	IW_TEST_CHECK(ctx, strcmp(error.text,
	                          "That file changed after it was opened or approved. Save a new copy instead.") == 0);
	iw_doc_close(&doc);
	iw_arena_free(&arena);
}

/* A picture with no stamp cannot be checked, so an in-place save is refused with the legacy's advice. */
static void wp5_doc_missing_stamp_refuses_the_save(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_wstring folder, path;
	iw_image image;
	iw_doc_state doc;
	iw_error error;
	iw_codec_settings settings = wp5_doc_settings();

	memset(&doc, 0, sizeof doc);
	memset(&error, 0, sizeof error);
	iw_arena_init_growable(&arena, 4096);
	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder) == IW_OK);
	path = iw_path_join(&arena, folder, IW_WSTR("wp5-nostamp.png"));
	IW_TEST_CHECK(ctx, wp5_doc_image(&image, 31) == IW_OK);
	IW_TEST_CHECK(ctx, wp5_doc_save_new(&image, path));
	iw_image_free(&image);
	IW_TEST_CHECK(ctx, wp5_doc_open_edited(&doc, path, &error, false, 32) == IW_OK);
	IW_TEST_CHECK(ctx, iw_doc_save(&doc, &settings, wp5_doc_progress(), &error) == IW_FAILED);
	IW_TEST_CHECK(ctx, strcmp(error.text, "The original cannot be verified. Use Save As to keep it unchanged.") == 0);
	iw_doc_close(&doc);
	iw_arena_free(&arena);
}

/* Save As never replaces a file: an existing destination is refused, and the original is left alone. */
static void wp5_doc_save_as_refuses_an_existing_destination(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_wstring folder, path;
	iw_image image;
	iw_doc_state doc;
	iw_error error;
	iw_codec_settings settings = wp5_doc_settings();

	memset(&doc, 0, sizeof doc);
	memset(&error, 0, sizeof error);
	iw_arena_init_growable(&arena, 4096);
	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder) == IW_OK);
	path = iw_path_join(&arena, folder, IW_WSTR("wp5-saveas.png"));
	IW_TEST_CHECK(ctx, wp5_doc_image(&image, 41) == IW_OK);
	IW_TEST_CHECK(ctx, wp5_doc_save_new(&image, path));
	iw_image_free(&image);
	IW_TEST_CHECK(ctx, wp5_doc_open_edited(&doc, path, &error, true, 42) == IW_OK);
	IW_TEST_CHECK(ctx, iw_doc_save_as(&doc, path, NULL, &settings, wp5_doc_progress(), &error) == IW_EXISTS);
	IW_TEST_CHECK(ctx, strcmp(error.text, "Save As does not replace existing files. Choose a new filename.") == 0);
	iw_doc_close(&doc);
	iw_arena_free(&arena);
}

/* An in-place save writes the edit over the file, keeps the original as <stem>-original<ext>, and leaves the document clean. */
static void wp5_doc_in_place_save_keeps_the_original(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_wstring folder, path, backup;
	iw_image image, reloaded;
	iw_doc_state doc;
	iw_error error;
	iw_codec_settings settings = wp5_doc_settings();

	memset(&doc, 0, sizeof doc);
	memset(&error, 0, sizeof error);
	iw_arena_init_growable(&arena, 4096);
	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder) == IW_OK);
	path = iw_path_join(&arena, folder, IW_WSTR("wp5-inplace.png"));
	backup = iw_path_join(&arena, folder, IW_WSTR("wp5-inplace-original.png"));
	IW_TEST_CHECK(ctx, wp5_doc_image(&image, 51) == IW_OK);
	IW_TEST_CHECK(ctx, wp5_doc_save_new(&image, path));
	iw_image_free(&image);
	IW_TEST_CHECK(ctx, wp5_doc_open_edited(&doc, path, &error, true, 52) == IW_OK);
	IW_TEST_CHECK(ctx, iw_doc_save(&doc, &settings, wp5_doc_progress(), &error) == IW_OK);
	IW_TEST_CHECK(ctx, !doc.dirty);
	IW_TEST_CHECK(ctx, wp5_doc_exists(backup));
	iw_image_init(&reloaded);
	IW_TEST_CHECK(ctx, iw_load_file(path, NULL, wp5_doc_progress(), &reloaded, &error) == IW_OK);
	IW_TEST_CHECK(ctx, wp5_doc_first_value(&reloaded) == 52);
	iw_image_free(&reloaded);
	iw_doc_close(&doc);
	iw_arena_free(&arena);
}

static const wchar_t* const wp5_doc_actions[] = {L"Edit 1", L"Edit 2", L"Edit 3", L"Edit 4",  L"Edit 5",  L"Edit 6",
                                                 L"Edit 7", L"Edit 8", L"Edit 9", L"Edit 10", L"Edit 11", L"Edit 12"};

/* Twelve edits keep eleven snapshots, the newest named after its edit. Eleven undos walk back through them, one picture at
   a time, to the second picture; nothing is left to undo after that. */
static void wp5_doc_undo_depth_and_round_trip(iw_check_ctx* ctx)
{
	iw_doc_state doc;
	iw_error error;
	iw_image image;
	uint32_t k;

	memset(&doc, 0, sizeof doc);
	memset(&error, 0, sizeof error);
	IW_TEST_CHECK(ctx, !iw_doc_can_undo(&doc));
	IW_TEST_CHECK(ctx, iw_doc_undo(&doc, &error) == IW_FAILED);
	IW_TEST_CHECK(ctx, wp5_doc_image(&image, 0) == IW_OK);
	IW_TEST_CHECK(ctx, iw_doc_open(&doc, iw_wstring_make(NULL, 0), NULL, &image, &error) == IW_OK);
	for (k = 1; k <= 12; ++k)
	{
		iw_image replacement;

		IW_TEST_CHECK(ctx, wp5_doc_image(&replacement, k) == IW_OK);
		replacement.original_format = k % 2 == 0 ? IW_PF_PALETTE8 : IW_PF_555;
		IW_TEST_CHECK(ctx,
		              iw_doc_set_with_history(&doc, &replacement,
		                                      iw_wstring_make(wp5_doc_actions[k - 1], wcslen(wp5_doc_actions[k - 1])),
		                                      &error) == IW_OK);
	}
	IW_TEST_CHECK(ctx, doc.undo_count == IW_UNDO_LIMIT);
	IW_TEST_CHECK(ctx, wp5_doc_wide_equal(iw_doc_undo_action(&doc), wp5_doc_actions[11]));
	IW_TEST_CHECK(ctx, wp5_doc_first_value(&doc.image) == 12);
	for (k = 1; k <= 11; ++k)
	{
		IW_TEST_CHECK(ctx, iw_doc_undo(&doc, &error) == IW_OK);
		IW_TEST_CHECK(ctx, wp5_doc_first_value(&doc.image) == 12 - k);
		IW_TEST_CHECK_EQ(ctx, doc.image.original_format, k % 2 == 0 ? IW_PF_PALETTE8 : IW_PF_555);
	}
	IW_TEST_CHECK(ctx, !iw_doc_can_undo(&doc));
	IW_TEST_CHECK(ctx, iw_doc_undo(&doc, &error) == IW_FAILED);
	iw_doc_close(&doc);
}

static const iw_test_case iw2x_wp5_doc_cases[] = {
	{"CleanDocumentSaveIsCancelled", wp5_doc_clean_save_is_cancelled},
	{"ChangedFileRefusesTheSave", wp5_doc_changed_file_refuses_the_save},
	{"MissingStampRefusesTheSave", wp5_doc_missing_stamp_refuses_the_save},
	{"SaveAsRefusesAnExistingDestination", wp5_doc_save_as_refuses_an_existing_destination},
	{"InPlaceSaveKeepsTheOriginal", wp5_doc_in_place_save_keeps_the_original},
	{"PublishFailureRestoresTheOriginal", wp5_doc_publish_failure_restores_the_original},
	{"UndoDepthAndRoundTrip", wp5_doc_undo_depth_and_round_trip},
};

const iw_test_suite iw2x_wp5_doc = IW_TEST_SUITE("doc", iw2x_wp5_doc_cases);
