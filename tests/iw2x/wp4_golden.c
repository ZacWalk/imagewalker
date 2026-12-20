/* WP4 golden tests: the loader and hashes behind wp4_golden.h. See that header for the layout and the grammar. */

#include "wp4_golden.h"

#include "iw_image.h"
#include "iw_test.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

#ifndef IW2X_GOLDEN_DIR
#define IW2X_GOLDEN_DIR "tests/golden/iw2x"
#endif

#define WP4_FNV_OFFSET UINT64_C(0xcbf29ce484222325)
#define WP4_FNV_PRIME UINT64_C(0x100000001b3)
#define WP4_TOKEN_CAP (WP4_GOLDEN_MAX_VALUES + 8)
#define WP4_FILE_CAP (64u * 1024u * 1024u)

/* The golden file, read once and kept for the process: the tests look keys up in it many times. */
static iw_arena wp4_golden_arena;
static bool wp4_golden_arena_ready;
static iw_view_u8 wp4_golden_text;
static bool wp4_golden_loaded;

typedef struct wp4_sink
{
	uint64_t hash;
} wp4_sink;

static void wp4_sink_byte(void* ctx, uint8_t byte)
{
	wp4_sink* sink = (wp4_sink*)ctx;
	sink->hash = (sink->hash ^ byte) * WP4_FNV_PRIME;
}

static void wp4_sink_u32(void* ctx, uint32_t v, void (*emit)(void*, uint8_t))
{
	emit(ctx, (uint8_t)v);
	emit(ctx, (uint8_t)(v >> 8));
	emit(ctx, (uint8_t)(v >> 16));
	emit(ctx, (uint8_t)(v >> 24));
}

/* A file's path under the golden folder: folder and name, then the suffix. */
static void wp4_path(char* buffer, size_t capacity, const char* folder, const char* name, const char* suffix)
{
	(void)snprintf(buffer, capacity, "%s/%s%s%s", IW2X_GOLDEN_DIR, folder, name, suffix);
}

/* Reads a whole file into the arena. */
bool wp4_read_file(const char* path, iw_arena* arena, iw_view_u8* out, iw_error* error)
{
	HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	LARGE_INTEGER size;
	iw_slice_u8 bytes;
	DWORD got = 0;

	if (file == INVALID_HANDLE_VALUE)
	{
		iw_error_set(error, IW_ACCESS_DENIED, "The golden file cannot be opened.");
		return false;
	}
	if (!GetFileSizeEx(file, &size) || size.QuadPart < 0 || size.QuadPart > (LONGLONG)WP4_FILE_CAP)
	{
		CloseHandle(file);
		iw_error_set(error, IW_MALFORMED, "The golden file has an unusable size.");
		return false;
	}
	bytes = iw_arena_bytes(arena, (size_t)size.QuadPart);
	if (bytes.p == NULL && size.QuadPart != 0)
	{
		CloseHandle(file);
		iw_error_set(error, IW_RESOURCE_LIMIT, "The golden file does not fit in memory.");
		return false;
	}
	if (size.QuadPart != 0 &&
	    (!ReadFile(file, bytes.p, (DWORD)size.QuadPart, &got, NULL) || got != (DWORD)size.QuadPart))
	{
		CloseHandle(file);
		iw_error_set(error, IW_FAILED, "The golden file cannot be read.");
		return false;
	}
	CloseHandle(file);
	out->p = bytes.p;
	out->len = bytes.len;
	return true;
}

static void wp4_malformed(iw_error* error)
{
	iw_error_set(error, IW_MALFORMED, "The fixture does not match the golden layout.");
}

bool wp4_fixture_load(const char* name, iw_arena* arena, iw_page* out, iw_error* error)
{
	char path[512];
	iw_view_u8 file;
	iw_reader reader;
	iw_view_u8 magic;
	uint32_t format;
	uint32_t width;
	uint32_t height;
	uint32_t stride;
	uint32_t palette_count;
	uint32_t bits_length;
	uint32_t expected_stride;
	iw_pixel_format pf;
	iw_page page;
	iw_view_u8 bits;
	uint32_t i;
	iw_status status;

	wp4_path(path, sizeof path, "fixtures/", name, ".iwpg");
	if (!wp4_read_file(path, arena, &file, error)) return false;

	reader = iw_reader_make(file);
	magic = iw_read_bytes(&reader, 4);
	format = iw_read_u32le(&reader);
	width = iw_read_u32le(&reader);
	height = iw_read_u32le(&reader);
	stride = iw_read_u32le(&reader);
	palette_count = iw_read_u32le(&reader);
	if (reader.failed || magic.len != 4 || memcmp(magic.p, "IWPG", 4) != 0) return (wp4_malformed(error), false);
	if (format >= IW_PF_COUNT || width == 0 || height == 0 || width > 65535u || height > 65535u)
		return (wp4_malformed(error), false);
	pf = (iw_pixel_format)format;
	if (palette_count != iw_palette_entries(pf)) return (wp4_malformed(error), false);
	if (!iw_storage_width(pf, (int32_t)width, &expected_stride) || stride != expected_stride)
		return (wp4_malformed(error), false);

	status = iw_page_alloc(arena, pf, 0, 0, (int32_t)width, (int32_t)height, &page);
	if (status != IW_OK)
	{
		iw_error_set(error, status, "The fixture does not fit in memory.");
		return false;
	}
	for (i = 0; i < palette_count; ++i) page.palette[i] = iw_read_u32le(&reader);
	bits_length = iw_read_u32le(&reader);
	if (reader.failed || bits_length != page.bits_len) return (wp4_malformed(error), false);
	bits = iw_read_bytes(&reader, bits_length);
	if (reader.failed || bits.len != bits_length) return (wp4_malformed(error), false);
	memcpy(page.bits, bits.p, bits_length);
	*out = page;
	return true;
}

static bool wp4_golden_load(iw_error* error)
{
	char path[512];

	if (!wp4_golden_arena_ready)
	{
		iw_arena_init_growable(&wp4_golden_arena, 64u * 1024u);
		wp4_golden_arena_ready = true;
	}
	if (!wp4_golden_loaded)
	{
		wp4_path(path, sizeof path, "", "imaging", ".golden");
		if (!wp4_read_file(path, &wp4_golden_arena, &wp4_golden_text, error)) return false;
		wp4_golden_loaded = true;
	}
	return true;
}

/* Splits a line at spaces into tokens. Returns how many; more than max is an error the caller reports. */
static size_t wp4_tokens(iw_string line, iw_string* tokens, size_t max, bool* overflow)
{
	size_t count = 0;
	size_t start = 0;
	size_t i;

	*overflow = false;
	for (i = 0; i <= line.len; ++i)
	{
		if (i == line.len || line.p[i] == ' ' || line.p[i] == '\r')
		{
			if (i > start)
			{
				if (count == max)
				{
					*overflow = true;
					return count;
				}
				tokens[count++] = iw_string_sub(line, start, i - start);
			}
			start = i + 1;
		}
	}
	return count;
}

static bool wp4_parse_int(iw_string s, int32_t* out)
{
	size_t i = 0;
	bool negative = false;
	int64_t value = 0;

	if (s.len == 0) return false;
	if (s.p[0] == '-')
	{
		negative = true;
		i = 1;
	}
	if (i == s.len) return false;
	for (; i < s.len; ++i)
	{
		if (s.p[i] < '0' || s.p[i] > '9') return false;
		value = value * 10 + (s.p[i] - '0');
		if (value > INT32_MAX + (int64_t)1) return false;
	}
	if (negative) value = -value;
	if (value < INT32_MIN || value > INT32_MAX) return false;
	*out = (int32_t)value;
	return true;
}

static bool wp4_parse_u32(iw_string s, uint32_t* out)
{
	int32_t value;
	if (!wp4_parse_int(s, &value) || value < 0) return false;
	*out = (uint32_t)value;
	return true;
}

static bool wp4_parse_hash(iw_string s, uint64_t* out)
{
	size_t i;
	uint64_t value = 0;

	if (s.len != 16) return false;
	for (i = 0; i < s.len; ++i)
	{
		const char c = (char)s.p[i];
		uint32_t digit;
		if (c >= '0' && c <= '9') digit = (uint32_t)(c - '0');
		else if (c >= 'a' && c <= 'f') digit = (uint32_t)(c - 'a' + 10);
		else return false;
		value = (value << 4) | digit;
	}
	*out = value;
	return true;
}

/* Decodes one case line's tokens into an entry. False for a line that does not follow the grammar. */
static bool wp4_decode(const iw_string* tokens, size_t count, wp4_golden_entry* out)
{
	memset(out, 0, sizeof *out);
	if (count < 3) return false;
	if (iw_string_eq(tokens[1], IW_STR("page")))
	{
		if (count != 7) return false;
		out->kind = WP4_GOLDEN_PAGE;
		return wp4_parse_u32(tokens[2], &out->format) && wp4_parse_int(tokens[3], &out->width) &&
		       wp4_parse_int(tokens[4], &out->height) && wp4_parse_u32(tokens[5], &out->palette_count) &&
		       wp4_parse_hash(tokens[6], &out->hash);
	}
	if (iw_string_eq(tokens[1], IW_STR("hash")))
	{
		if (count != 3) return false;
		out->kind = WP4_GOLDEN_HASH;
		return wp4_parse_hash(tokens[2], &out->hash);
	}
	if (iw_string_eq(tokens[1], IW_STR("values")))
	{
		uint32_t n;
		uint32_t i;
		if (!wp4_parse_u32(tokens[2], &n) || n > WP4_GOLDEN_MAX_VALUES || count != 3u + n) return false;
		out->kind = WP4_GOLDEN_VALUES;
		out->count = n;
		for (i = 0; i < n; ++i)
		{
			if (!wp4_parse_int(tokens[3 + i], &out->values[i])) return false;
		}
		return true;
	}
	return false;
}

bool wp4_golden_lookup(const char* key, wp4_golden_entry* out)
{
	iw_error error;
	iw_string text;
	iw_string want = iw_string_cstr(key);
	size_t start = 0;
	iw_string tokens[WP4_TOKEN_CAP];

	if (!wp4_golden_load(&error)) return false;
	text = iw_string_make(wp4_golden_text.p, wp4_golden_text.len);
	while (start < text.len)
	{
		size_t end = start;
		iw_string line;
		size_t count;
		bool overflow;

		while (end < text.len && text.p[end] != '\n') ++end;
		line = iw_string_sub(text, start, end - start);
		start = end + 1;
		if (line.len == 0 || line.p[0] == '#') continue;
		count = wp4_tokens(line, tokens, WP4_TOKEN_CAP, &overflow);
		if (overflow || count == 0 || !iw_string_eq(tokens[0], want)) continue;
		return wp4_decode(tokens, count, out);
	}
	return false;
}

void wp4_page_stream(const iw_page* page, void (*emit)(void* ctx, uint8_t byte), void* ctx)
{
	const uint32_t bits = iw_pixel_bits(page->format);
	const uint64_t row_bits = (uint64_t)(uint32_t)page->width * bits;
	const size_t row_bytes = (size_t)((row_bits + 7) / 8);
	const uint32_t used_last = (uint32_t)(row_bits - 8u * (row_bytes - 1u));
	const uint8_t last_mask = used_last >= 8 ? 0xFF : (uint8_t)(0xFFu << (8u - used_last));
	const uint32_t palette_count = iw_palette_entries(page->format);
	uint32_t i;
	int32_t y;
	size_t x;

	wp4_sink_u32(ctx, (uint32_t)page->format, emit);
	wp4_sink_u32(ctx, (uint32_t)page->width, emit);
	wp4_sink_u32(ctx, (uint32_t)page->height, emit);
	wp4_sink_u32(ctx, palette_count, emit);
	for (i = 0; i < palette_count; ++i) wp4_sink_u32(ctx, page->palette[i], emit);
	for (y = 0; y < page->height; ++y)
	{
		const uint8_t* row = page->bits + (size_t)page->stride * (size_t)y;
		for (x = 0; x + 1 < row_bytes; ++x) emit(ctx, row[x]);
		emit(ctx, (uint8_t)(row[row_bytes - 1] & last_mask));
	}
}

uint64_t wp4_hash_page(const iw_page* page)
{
	wp4_sink sink;
	sink.hash = WP4_FNV_OFFSET;
	wp4_page_stream(page, wp4_sink_byte, &sink);
	return sink.hash;
}

uint64_t wp4_hash_histogram(const iw_histogram* histogram)
{
	wp4_sink sink;
	uint32_t c;
	uint32_t i;

	sink.hash = WP4_FNV_OFFSET;
	for (c = 0; c < 3; ++c)
	{
		for (i = 0; i < 256; ++i) wp4_sink_u32(&sink, histogram->count[c][i], wp4_sink_byte);
	}
	wp4_sink_u32(&sink, histogram->max, wp4_sink_byte);
	return sink.hash;
}

uint64_t wp4_hash_dib(const uint32_t* pixels, int32_t width, int32_t height, size_t words_per_row)
{
	wp4_sink sink;
	int32_t y;
	int32_t x;

	sink.hash = WP4_FNV_OFFSET;
	for (y = 0; y < height; ++y)
	{
		for (x = 0; x < width; ++x)
		{
			wp4_sink_u32(&sink, pixels[(size_t)y * words_per_row + (size_t)x], wp4_sink_byte);
		}
	}
	return sink.hash;
}

void wp4_check_page(iw_check_ctx* ctx, const char* key, const iw_page* page)
{
	wp4_golden_entry e;
	char msg[320];
	const uint64_t hash = wp4_hash_page(page);
	const bool found = wp4_golden_lookup(key, &e);

	ctx->checks++;
	if (!found)
	{
		(void)snprintf(msg, sizeof msg, "golden line %s is missing or malformed", key);
		iw_test_fail(ctx, msg, __FILE__, __LINE__);
		return;
	}
	if (e.kind != WP4_GOLDEN_PAGE || e.format != (uint32_t)page->format || e.width != page->width ||
	    e.height != page->height || e.palette_count != iw_palette_entries(page->format) || e.hash != hash)
	{
		(void)snprintf(msg, sizeof msg,
		               "%s: page format %u %" PRId32 "x%" PRId32 " hash %016" PRIx64 ", golden format %" PRIu32
		               " %" PRId32 "x%" PRId32 " hash %016" PRIx64,
		               key, (uint32_t)page->format, page->width, page->height, hash, e.format, e.width, e.height,
		               e.hash);
		iw_test_fail(ctx, msg, __FILE__, __LINE__);
	}
}

void wp4_check_hash(iw_check_ctx* ctx, const char* key, uint64_t hash)
{
	wp4_golden_entry e;
	char msg[256];
	const bool found = wp4_golden_lookup(key, &e);

	ctx->checks++;
	if (!found)
	{
		(void)snprintf(msg, sizeof msg, "golden line %s is missing or malformed", key);
		iw_test_fail(ctx, msg, __FILE__, __LINE__);
		return;
	}
	if (e.kind != WP4_GOLDEN_HASH || e.hash != hash)
	{
		(void)snprintf(msg, sizeof msg, "%s: hash %016" PRIx64 ", golden %016" PRIx64, key, hash, e.hash);
		iw_test_fail(ctx, msg, __FILE__, __LINE__);
	}
}

void wp4_check_values(iw_check_ctx* ctx, const char* key, const int32_t* values, uint32_t count)
{
	wp4_golden_entry e;
	char msg[256];
	uint32_t i;
	bool same;

	ctx->checks++;
	if (!wp4_golden_lookup(key, &e))
	{
		(void)snprintf(msg, sizeof msg, "golden line %s is missing or malformed", key);
		iw_test_fail(ctx, msg, __FILE__, __LINE__);
		return;
	}
	same = e.kind == WP4_GOLDEN_VALUES && e.count == count;
	for (i = 0; same && i < count; ++i) same = e.values[i] == values[i];
	if (!same)
	{
		(void)snprintf(msg, sizeof msg, "%s: %u values differ from the golden line (%u values)", key, count, e.count);
		iw_test_fail(ctx, msg, __FILE__, __LINE__);
	}
}
