/* WP4 golden tests: the fixtures and the reference outputs the imaging engine is compared against, byte for byte.

   The reference files live in tests\golden\iw2x (README.md there says how they were made, from the legacy code at the
   freeze commit). IW2X_GOLDEN_DIR names that folder; CMake sets it for the test sources. Helpers here load a fixture as a
   page, look a case key up in imaging.golden, hash a result the way the harness does (FNV-1a 64 over the canonical byte
   stream of the README), and report a mismatch through the harness. */

#ifndef WP4_GOLDEN_H
#define WP4_GOLDEN_H

#include "iw_image.h"
#include "iw_test.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* One line of imaging.golden. */
typedef enum wp4_golden_kind
{
	WP4_GOLDEN_NONE,
	WP4_GOLDEN_PAGE,  /* a page: format, width, height, palette count and the canonical hash */
	WP4_GOLDEN_HASH,  /* a hash of some other canonical stream (histograms, draw) */
	WP4_GOLDEN_VALUES /* a list of signed integers */
} wp4_golden_kind;

#define WP4_GOLDEN_MAX_VALUES 96

typedef struct wp4_golden_entry
{
	wp4_golden_kind kind;
	uint32_t format;
	int32_t width;
	int32_t height;
	uint32_t palette_count;
	uint64_t hash;
	uint32_t count;
	int32_t values[WP4_GOLDEN_MAX_VALUES];
} wp4_golden_entry;

/* Reads one fixture (fixtures\<name>.iwpg) into out as a page allocated in arena. False, with the reason written to
   error, when the file is missing or does not match the layout. */
bool wp4_fixture_load(const char* name, iw_arena* arena, iw_page* out, iw_error* error);

/* Reads a whole file into arena. False, with the reason written to error, when it cannot be read. */
bool wp4_read_file(const char* path, iw_arena* arena, iw_view_u8* out, iw_error* error);

/* Finds a case key in imaging.golden. False when the key has no line, or the file cannot be read. */
bool wp4_golden_lookup(const char* key, wp4_golden_entry* out);

/* The canonical hashes: a page (format, size, palette, rows without padding), a histogram, and a 32-bit DIB of w x h
   pixels read top-down. Each is FNV-1a 64 over the byte stream the README describes. */
uint64_t wp4_hash_page(const iw_page* page);
uint64_t wp4_hash_histogram(const iw_histogram* histogram);
uint64_t wp4_hash_dib(const uint32_t* pixels, int32_t width, int32_t height, size_t words_per_row);

/* Checks a result against the golden line for key, recording any mismatch as a failed check of ctx. A missing key fails. */
void wp4_check_page(iw_check_ctx* ctx, const char* key, const iw_page* page);
void wp4_check_hash(iw_check_ctx* ctx, const char* key, uint64_t hash);
void wp4_check_values(iw_check_ctx* ctx, const char* key, const int32_t* values, uint32_t count);

/* The canonical byte stream of a page, streamed through fn one byte at a time, so the full stream can be stored for a
   byte-level diff. */
void wp4_page_stream(const iw_page* page, void (*emit)(void* ctx, uint8_t byte), void* ctx);

#endif
