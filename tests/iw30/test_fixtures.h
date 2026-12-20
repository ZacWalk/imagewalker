// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Shared test fixtures and helpers used by more than one test file: TestSystem.h (run folder,
// TempBaseScope, fixture_folder, file_identities_known, pinned_moves_known), PhotoFixtures.h (synthetic JPEG/EXIF
// byte fixtures), TestUi.h (headless frame/host fakes, MainWindowAccess), platform-specific test helpers
// (test_platform_win.c / test_platform_linux.c), and Tests.cpp's make_item and rect_equals.

#ifndef IW3_TEST_FIXTURES_H
#define IW3_TEST_FIXTURES_H

#include "app_undo.h"
#include "files.h"
#include "iw3_base.h"
#include "libdesktop/draw/test_host.h"
#include "libdesktop/draw/text.h"
#include "libdesktop/ui/snapshot.h"
#include "libdesktop/ui/window.h"
#include "test.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- General helpers from Tests.cpp -------------------------------------------------------------------------- */

typedef struct iw3_test_element
{
	int32_t id;
	ld_rect bounds;
} iw3_test_element;

/* Creates a test layout element with id and bounds. */
iw3_test_element iw3_test_make_item(int32_t id, ld_rect bounds);

/* Returns true if rectangles a and b have identical coordinates and dimensions. */
bool iw3_test_rect_equals(ld_rect a, ld_rect b);

/* ---- TestSystem.h: temp base scope and run-owned folders ----------------------------------------------------- */

/* Pushes base as the active temp root, returning the previous base in prev_out (if non-NULL). */
void iw3_test_temp_base_begin(dd_string base, dd_slice_u8 prev_out, dd_string* prev_view);

/* Restores the previous temp base. */
void iw3_test_temp_base_end(dd_string previous);

/* Returns the currently active temp base, or empty if none. */
dd_string iw3_test_temp_base_active(void);

/* Returns the run's own temp folder (creating it on first call), written into out. */
dd_string iw3_test_run_folder(dd_slice_u8 out);

/* Reserves a unique path in the run's folder (not yet created on disk), written into out. Empty on failure. */
dd_string iw3_test_fixture_folder(const char* name, dd_slice_u8 out);

/* Removes all files and folders created inside the run's folder, appending any failure messages (dd_string,
   interned) to out_failures (if non-NULL). */
void iw3_test_delete_temps(iw3_array* out_failures);

/* Whether libdesktop reports file identities (volume + file id) on this system. */
bool iw3_test_file_identities_known(void);

/* Logs "[ SKIP ] <what>: libdesktop reports no file identities on this system\n". */
void iw3_test_skip_without_identities(dd_test* t, const char* what);

/* Whether libdesktop can rename a file by its pinning handle on this system. */
bool iw3_test_pinned_moves_known(void);

/* ---- Platform-specific helpers (test_platform_win.c / test_platform_linux.c) --------------------------------- */

/* Converts a Windows-spelled path ("C:\\a\\b") to the host platform's path spelling in out. */
dd_string iw3_test_fixture_path(const char* windows_path, dd_slice_u8 out);

/* Returns the exact filename as stored on disk in its parent directory, or empty if absent. */
dd_string iw3_test_stored_name(dd_string path, dd_slice_u8 out);

/* Whether two spellings differing only in case name the same file on disk. */
bool iw3_test_names_ignore_case(void);

/* Whether a file held open exclusively blocks rename/write by another handle. */
bool iw3_test_held_files_are_exclusive(void);

/* Converts a Windows program fixture name ("foo.exe") to the host platform's name in out. */
dd_string iw3_test_program_fixture(const char* windows_name, dd_slice_u8 out);

/* Runs platform-specific checks on tool program naming rules. */
void iw3_test_check_program_names(dd_test* t);

/* Writes an 8x8 JPEG with EXIF ASCII camera/date tags to path. */
bool iw3_test_write_exif_jpeg(dd_string path);

/* Checks platform-specific high-contrast theme colours. */
void iw3_test_check_contrast_colours(dd_test* t);

/* ---- PhotoFixtures.h: synthetic JPEG/EXIF/ICC fixtures ------------------------------------------------------- */

typedef enum iw3_test_container
{
	IW3_TEST_CONTAINER_JPEG = 0,
	IW3_TEST_CONTAINER_PNG,
	IW3_TEST_CONTAINER_TIFF
} iw3_test_container;

typedef struct iw3_test_photo
{
	iw3_test_container container;
	int32_t orientation; /* 0 writes no orientation tag */
	bool camera;         /* EXIF camera, date, GPS, maker note, pixel size, XMP orientation */
	bool cmyk;
	dd_string profile;
	const char* png_text;
} iw3_test_photo;

/* Returns the 16-byte synthetic MakerNote fixture. */
dd_view_u8 iw3_test_maker_note(void);

/* Formats bytes as lowercase hex into out. */
dd_string iw3_test_hex(dd_view_u8 bytes, dd_slice_u8 out);

/* Reads all bytes of path into out (uint8_t elements). Returns true on success. */
bool iw3_test_read_bytes(dd_string path, iw3_array* out);

/* Writes bytes to path (creating or truncating). Returns true on success. */
bool iw3_test_write_bytes(dd_string path, dd_view_u8 bytes);

typedef struct iw3_test_jpeg_segment
{
	uint8_t marker;
	iw3_array payload; /* uint8_t */
} iw3_test_jpeg_segment;

/* Parses JPEG header segments before SOS (0xDA) into out (iw3_test_jpeg_segment elements). */
void iw3_test_header_segments(dd_view_u8 bytes, iw3_array* out);
void iw3_test_header_segments_free(iw3_array* segments);

/* Appends a JPEG marker segment to out (uint8_t elements). */
void iw3_test_append_segment(iw3_array* out, uint8_t marker, dd_view_u8 payload);

/* Builds a synthetic EXIF APP1 segment into out (uint8_t elements). */
void iw3_test_exif_segment(iw3_array* out, bool little_endian, uint32_t orientation_type, uint32_t first_directory);

/* Reads a 1..4-byte unsigned integer at offset `at` from bytes. */
uint32_t iw3_test_read_number(dd_view_u8 bytes, size_t at, size_t size, bool little_endian);

/* Platform photo fixture writers/readers (WIC on Windows, no-op on Linux). */
bool iw3_test_photo_writer_available(void);
dd_string iw3_test_system_profile(const char* name, dd_slice_u8 out);
bool iw3_test_write_photo(dd_string path, const iw3_image* stored, const iw3_test_photo* photo);
dd_string iw3_test_property_text(dd_string path, const char* query, dd_slice_u8 out);
void iw3_test_profile_spaces(dd_string path, iw3_array* out_spaces); /* dd_string interned */

/* ---- Media test helpers (platform_win / platform_linux) ------------------------------------------------------ */

typedef bool iw3_test_ready_fn(void* ctx);

void iw3_test_check_media_imports(dd_test* t);
bool iw3_test_wait_until(iw3_test_ready_fn* ready, void* ctx, uint32_t timeout_ms);
void iw3_test_without_system_media_begin(void);
void iw3_test_without_system_media_end(void);
void iw3_test_check_unavailable_injection(dd_test* t);

/* ---- TestUi.h: MainWindowAccess and headless UI test helpers ------------------------------------------------- */

enum
{
	IW3_TEST_UI_POPUPS = 16,
	IW3_TEST_UI_CLIPBOARD = 4096
};

typedef struct iw3_ui_test_popup
{
	uint32_t popup;
	uint32_t kind;
	uint32_t flags;
	ld_rect bounds;
	bool open;
	char title[64];
} iw3_ui_test_popup;

typedef struct iw3_ui_test_host
{
	dd_test* t;
	ui_host host;
	draw_text_host engine;
	draw_text_cache* text;
	dd_slice_u8 text_block;
	double now;
	uint32_t invalidated;
	uint32_t wakes;
	double wake_at;
	uint8_t clipboard[IW3_TEST_UI_CLIPBOARD];
	size_t clipboard_len;
	bool clipboard_has;
	iw3_ui_test_popup popups[IW3_TEST_UI_POPUPS];
	uint32_t popup_opens;
	uint32_t popup_closes;
	uint32_t cursor;
	ld_rect ime;
	bool ime_on;
	uint32_t window_state;
} iw3_ui_test_host;

typedef struct iw3_ui_test_window
{
	dd_test* t;
	iw3_ui_test_host* host;
	ui_window* w;
	dd_slice_u8 block;
	dd_arena scratch;
	dd_arena frame;
	dd_arena_mark frame_start;
	ui_app_def tables;
	ui_frame last;
	bool drew;
	uint64_t frames;
	ld_size size;
	float scale;
} iw3_ui_test_window;

typedef struct iw3_ui_test_fixture
{
	dd_test* t;
	iw3_ui_test_host host;
	iw3_ui_test_window window;
} iw3_ui_test_fixture;

iw3_ui_test_fixture* iw3_ui_test_begin(dd_test* t, const ui_app_def* tables, ld_size size, float scale);
void iw3_ui_test_end(iw3_ui_test_fixture* fx);
dd_status iw3_ui_test_show(iw3_ui_test_fixture* fx, ui_view* view);
bool iw3_ui_test_frame(iw3_ui_test_window* tw);
const ui_snapshot* iw3_ui_test_snapshot(iw3_ui_test_window* tw);

typedef enum iw3_test_frame_kind
{
	IW3_TEST_FRAME_RECORDING = 0,
	IW3_TEST_FRAME_HEADLESS
} iw3_test_frame_kind;

typedef struct iw3_main_window_access
{
	iw3_undo_history* previous_history;
	bool has_previous_history;
	iw3_test_frame_kind frame_kind;
	iw3_ui_test_fixture* ui_fx;
} iw3_main_window_access;

/* Initializes a headless/recording MainWindowAccess, optionally installing history. */
bool iw3_main_window_access_init(iw3_main_window_access* self, dd_test* t, iw3_undo_history* history,
                                 iw3_test_frame_kind frame_kind);

/* Tears down MainWindowAccess and restores previous undo history. */
void iw3_main_window_access_fini(iw3_main_window_access* self);

/* Returns whether undo is available on the window. */
bool iw3_main_window_access_can_undo(const iw3_main_window_access* self);

void iw3_test_begin_folder_scan(dd_string folder, uint32_t generation);
void iw3_test_finish_folder_scan(uint32_t generation, dd_string folder, const iw3_folder_item* items, size_t count,
                                 dd_status status, dd_string open_item);

/* Returns the currently editable item path, or empty. */
dd_string iw3_main_window_access_editable_item(const iw3_main_window_access* self);

/* Pumps UI events/frames on a headless MainWindowAccess. */
void iw3_main_window_access_pump(iw3_main_window_access* self);

#ifdef __cplusplus
}
#endif

#endif
