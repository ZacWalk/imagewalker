/* WP6 search check: the text query and the criteria against the golden tests\golden\iw2x\search\search.golden. The golden lists the
   inputs (record, query, filter and spec lines) and, after each, the lines the legacy rules give for them: the terms a query
   parses to, whether each field of each record matches them, whether a file-name pattern matches each record's name, and whether
   each record passes each criteria set. The legacy harness that computed those lines is not in the repository. This check reads the
   inputs, runs the port (iw_search_query_parse, iw_search_query_match, iw_search_name_match and iw_search_matches) with the words
   the release loads (AND, OR, NOT) and the golden's clock, writes the same text, and compares it with the golden line by line. */

#include "iw_search.h"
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

/* The clock every date rule of the golden reads: 2026-06-01 12:00 UTC. */
#define WP6_SEARCH_NOW UINT64_C(134247888000000000)
#define WP6_SEARCH_RECORDS_MAX 64
#define WP6_SEARCH_QUERIES_MIN 40
#define WP6_SEARCH_GOLDEN_BYTES (128u * 1024u)
#define WP6_SEARCH_OUTPUT_BYTES (256u * 1024u)
#define WP6_SEARCH_LINE_CHARS 1024

/* A record line of the golden: the fields the criteria read. */
typedef struct wp6_record
{
	iw_wstring name;
	uint64_t size;
	uint64_t last_write;
	uint64_t date_taken;
	bool is_image;
	iw_wstring title;
	iw_wstring tags;
	iw_wstring description;
} wp6_record;

/* The text the check writes, which is compared with the golden at the end. */
typedef struct wp6_out
{
	char* p;
	size_t len;
	size_t cap;
	bool failed;
} wp6_out;

/* The bytes of text as wide text in the arena. With decode set, \t is a tab, as the query and filter lines write it. */
static iw_wstring wp6_wide(wp6_text text, bool decode, iw_arena* a)
{
	wchar_t* p = (wchar_t*)iw_arena_array(a, text.len + 1, sizeof(wchar_t), sizeof(wchar_t));
	size_t n = 0;
	size_t i;
	if (p == NULL) return iw_wstring_make(NULL, 0);
	for (i = 0; i < text.len; ++i)
	{
		if (decode && text.p[i] == '\\' && i + 1 < text.len && text.p[i + 1] == 't')
		{
			p[n++] = L'\t';
			++i;
		}
		else
		{
			p[n++] = (wchar_t)(unsigned char)text.p[i];
		}
	}
	p[n] = 0;
	return iw_wstring_make(p, n);
}

/* The text as the golden writes it: ASCII, with a tab written \t. False when it does not fit in capacity. */
static bool wp6_show(iw_wstring s, char* out, size_t capacity)
{
	size_t n = 0;
	size_t i;
	for (i = 0; i < s.len; ++i)
	{
		const wchar_t c = s.p[i];
		const size_t width = c == L'\t' ? 2 : 1;
		if (n + width + 1 > capacity) return false;
		if (c == L'\t')
		{
			out[n++] = '\\';
			out[n++] = 't';
		}
		else
		{
			out[n++] = c < 128 ? (char)c : '?';
		}
	}
	out[n] = 0;
	return true;
}

static void wp6_out_bytes(wp6_out* out, const char* s, size_t n)
{
	if (out->failed || n > out->cap - out->len)
	{
		out->failed = true;
		return;
	}
	memcpy(out->p + out->len, s, n);
	out->len += n;
}

static void wp6_out_line(wp6_out* out, const char* s)
{
	wp6_out_bytes(out, s, strlen(s));
	wp6_out_bytes(out, "\n", 1);
}

static const char* wp6_flag(bool value)
{
	return value ? "1" : "0";
}

/* A record's fields, in the order the golden lists them: name, size, last write, date taken, image, title, tags, description. */
static bool wp6_parse_record(const wp6_text* f, wp6_record* r, iw_arena* a)
{
	uint64_t image = 0;
	r->name = wp6_wide(f[0], false, a);
	r->title = wp6_wide(f[5], false, a);
	r->tags = wp6_wide(f[6], false, a);
	r->description = wp6_wide(f[7], false, a);
	if (!wp6_u64(f[1], &r->size) || !wp6_u64(f[2], &r->last_write) || !wp6_u64(f[3], &r->date_taken) ||
	    !wp6_u64(f[4], &image))
		return false;
	r->is_image = image != 0;
	return true;
}

/* A 0 or 1 field of a spec line. */
static bool wp6_flag_field(wp6_text text, bool* value)
{
	uint64_t number = 0;
	if (!wp6_u64(text, &number) || number > 1) return false;
	*value = number != 0;
	return true;
}

/* The fields of a spec line (text, size on, size option, size KB, modified on, days, taken on, year, month, images on), into spec. */
static bool wp6_parse_spec(wp6_text line, iw_search_spec* spec, iw_arena* a)
{
	wp6_text f[10];
	int64_t kb = 0;
	int64_t option = 0;
	int64_t days = 0;
	int64_t year = 0;
	int64_t month = 0;

	memset(spec, 0, sizeof *spec);
	if (wp6_split(wp6_text_from(line, 5), '|', f, 10) != 10 || !wp6_i64(f[2], &option) || !wp6_i64(f[3], &kb) ||
	    !wp6_i64(f[5], &days) || !wp6_i64(f[7], &year) || !wp6_i64(f[8], &month))
		return false;
	spec->text = wp6_wide(f[0], false, a);
	spec->size_option = (int32_t)option;
	spec->size_kb = (int32_t)kb;
	spec->number_of_days = (int32_t)days;
	spec->year = (int32_t)year;
	spec->month = (int32_t)month;
	return wp6_flag_field(f[1], &spec->size_enabled) && wp6_flag_field(f[4], &spec->modified_enabled) &&
	       wp6_flag_field(f[6], &spec->taken_enabled) && wp6_flag_field(f[9], &spec->only_images);
}

static void wp6_search_golden_matches_the_legacy(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_arena scratch;
	iw_wstring golden_path;
	iw_search_words words;
	char* golden;
	wp6_out out;
	wp6_record records[WP6_SEARCH_RECORDS_MAX];
	size_t record_count = 0;
	size_t golden_length = 0;
	size_t cursor = 0;
	size_t queries = 0;
	size_t filters = 0;
	size_t specs = 0;
	bool ready;
	wp6_text line;
	char buffer[WP6_SEARCH_LINE_CHARS];

	iw_arena_init_growable(&arena, 16 * 1024);
	iw_arena_init_growable(&scratch, 16 * 1024);
	golden = iw_arena_alloc(&arena, WP6_SEARCH_GOLDEN_BYTES, 1);
	out.p = iw_arena_alloc(&arena, WP6_SEARCH_OUTPUT_BYTES, 1);
	out.len = 0;
	out.cap = WP6_SEARCH_OUTPUT_BYTES;
	out.failed = false;
	if (golden == NULL || out.p == NULL)
	{
		IW_TEST_CHECK(ctx, false);
		iw_arena_free(&scratch);
		iw_arena_free(&arena);
		return;
	}

	golden_path = iw_arena_wstring(&arena,
	                               iw_utf8_to_wide(&arena, iw_string_cstr(IW2X_GOLDEN_DIR "/search/search.golden")));
	ready = golden_path.p != NULL && wp6_read_file(golden_path.p, golden, WP6_SEARCH_GOLDEN_BYTES, &golden_length);
	IW_TEST_CHECK(ctx, ready);

	/* The release's words: the golden's legacy strings are AND, OR and NOT. */
	words = iw_search_words_load();
	IW_TEST_CHECK(ctx, iw_wstring_eq(words.and_word, IW_WSTR("AND")) && iw_wstring_eq(words.or_word, IW_WSTR("OR")) &&
	                       iw_wstring_eq(words.not_word, IW_WSTR("NOT")));

	while (ready && wp6_next_line(golden, golden_length, &cursor, &line))
	{
		if (line.len == 0 || line.p[0] == '#')
		{
			wp6_out_bytes(&out, line.p, line.len);
			wp6_out_bytes(&out, "\n", 1);
		}
		else if (wp6_text_starts(line, "record "))
		{
			wp6_text f[8];
			ready = wp6_split(wp6_text_from(line, 7), '|', f, 8) == 8 && record_count < WP6_SEARCH_RECORDS_MAX &&
			        wp6_parse_record(f, &records[record_count], &arena);
			++record_count;
			wp6_out_bytes(&out, line.p, line.len);
			wp6_out_bytes(&out, "\n", 1);
		}
		else if (wp6_text_starts(line, "query "))
		{
			const iw_wstring text = wp6_wide(wp6_text_from(line, 6), true, &arena);
			iw_search_query query;
			size_t k;
			size_t r;

			ready = iw_search_query_parse(&arena, &words, text, &query) == IW_OK;
			++queries;
			wp6_out_bytes(&out, line.p, line.len);
			wp6_out_bytes(&out, "\n", 1);
			(void)snprintf(buffer, sizeof buffer, "nodes %zu", query.count);
			wp6_out_line(&out, buffer);
			for (k = 0; ready && k < query.count; ++k)
			{
				char shown[WP6_SEARCH_LINE_CHARS / 2];
				char upper[WP6_SEARCH_LINE_CHARS / 2];
				ready = wp6_show(query.nodes[k].text, shown, sizeof shown) &&
				        wp6_show(query.nodes[k].upper, upper, sizeof upper);
				(void)snprintf(buffer, sizeof buffer, "node %zu %u [%s] [%s]", k, (unsigned)query.nodes[k].se, shown,
				               upper);
				wp6_out_line(&out, buffer);
			}
			for (r = 0; r < record_count; ++r)
			{
				const bool title = iw_search_query_match(&scratch, &query, records[r].title);
				const bool tags = iw_search_query_match(&scratch, &query, records[r].tags);
				const bool description = iw_search_query_match(&scratch, &query, records[r].description);
				const bool text_match = query.count != 0 && (title || tags || description);
				(void)snprintf(buffer, sizeof buffer, "match %zu %s %s %s %s", r, wp6_flag(title), wp6_flag(tags),
				               wp6_flag(description), wp6_flag(text_match));
				wp6_out_line(&out, buffer);
			}
		}
		else if (wp6_text_starts(line, "filter "))
		{
			const iw_wstring pattern = wp6_wide(wp6_text_from(line, 7), true, &arena);
			size_t r;
			wp6_out_bytes(&out, line.p, line.len);
			wp6_out_bytes(&out, "\n", 1);
			for (r = 0; r < record_count; ++r)
			{
				const bool matched = iw_search_name_match(&scratch, pattern, records[r].name);
				(void)snprintf(buffer, sizeof buffer, "name %zu %zu %s", filters, r, wp6_flag(matched));
				wp6_out_line(&out, buffer);
			}
			++filters;
		}
		else if (wp6_text_starts(line, "spec "))
		{
			iw_search_spec spec;
			iw_search_query query;
			size_t r;

			ready = wp6_parse_spec(line, &spec, &arena);
			ready = ready && iw_search_query_parse(&arena, &words, spec.text, &query) == IW_OK;
			++specs;
			wp6_out_bytes(&out, line.p, line.len);
			wp6_out_bytes(&out, "\n", 1);
			for (r = 0; ready && r < record_count; ++r)
			{
				iw_search_fields fields;
				bool matched;
				fields.name = records[r].name;
				fields.size = records[r].size;
				fields.last_write = records[r].last_write;
				fields.date_taken = records[r].date_taken;
				fields.is_image = records[r].is_image;
				fields.title = records[r].title;
				fields.tags = records[r].tags;
				fields.description = records[r].description;
				matched = iw_search_matches(&scratch, &spec, &query, &fields, WP6_SEARCH_NOW);
				(void)snprintf(buffer, sizeof buffer, "item %zu %zu %s", specs - 1, r, wp6_flag(matched));
				wp6_out_line(&out, buffer);
			}
		}
		else if (wp6_text_starts(line, "nodes ") || wp6_text_starts(line, "node ") || wp6_text_starts(line, "match ") ||
		         wp6_text_starts(line, "name ") || wp6_text_starts(line, "item "))
		{
			/* An output line from an earlier run: regenerated, not copied. */
		}
		else
		{
			ready = false;
		}
	}

	IW_TEST_CHECK(ctx, ready);
	IW_TEST_CHECK(ctx, !out.failed);
	IW_TEST_CHECK(ctx, queries >= WP6_SEARCH_QUERIES_MIN);

	/* Line by line, the whole text must be the golden: the inputs as they are and the legacy's lines after them. */
	if (ready && !out.failed)
	{
		size_t want_cursor = 0;
		size_t got_cursor = 0;
		size_t number = 0;
		wp6_text want;
		wp6_text got;
		bool same = true;
		for (;;)
		{
			const bool has_want = wp6_next_line(out.p, out.len, &want_cursor, &want);
			const bool has_got = wp6_next_line(golden, golden_length, &got_cursor, &got);
			if (!has_want && !has_got) break;
			++number;
			if (!has_want || !has_got || !wp6_text_equal(want, got))
			{
				same = false;
				break;
			}
		}
		ctx->checks++;
		if (!same)
		{
			(void)snprintf(buffer, sizeof buffer, "search.golden line %zu is what the legacy does not give", number);
			iw_test_fail(ctx, buffer, __FILE__, __LINE__);
		}
	}

	iw_arena_free(&scratch);
	iw_arena_free(&arena);
}

/* The golden's fixture records follow the synthetic ones, in the order of fixture_times.txt. */
#define WP6_SEARCH_FIXTURE_FIRST 12
#define WP6_SEARCH_FIXTURE_TIMES_BYTES (16u * 1024u)

/* Waits, for at most timeout_ms, until the open folder's search has finished. */
static bool wp6_wait_while_searching(DWORD timeout_ms)
{
	const DWORD start = GetTickCount();
	while (iw_folder_is_searching(&app.folder))
	{
		if (GetTickCount() - start > timeout_ms) return false;
		Sleep(10);
	}
	return true;
}

/* Whether an item's name is the golden's text (the names are ASCII). */
static bool wp6_name_is(iw_wstring name, wp6_text text)
{
	size_t i;
	if (name.len != text.len) return false;
	for (i = 0; i < text.len; ++i)
	{
		if (name.p[i] != (wchar_t)(unsigned char)text.p[i]) return false;
	}
	return true;
}

/* A criteria set that reads a date is left out: the golden's clock is fixed, and the check runs on the real one. */
static bool wp6_reads_a_date(const iw_search_spec* spec)
{
	return spec->modified_enabled || spec->taken_enabled;
}

/* A search over the fixture for each criteria set of the golden that reads no date. Its results must be the golden's fixture
   records the set matches, each once: the folder's own items, its files and folders, read through the shell. */
static void wp6_search_over_the_fixture_matches_the_golden(iw_check_ctx* ctx)
{
	iw_arena arena;
	iw_wstring folder = iw_wstring_make(NULL, 0);
	iw_wstring fixture_dir;
	iw_wstring golden_path;
	iw_wstring times_path;
	iw_search_words words;
	iw_error error;
	char* golden;
	char* times;
	size_t golden_length = 0;
	size_t times_length = 0;
	size_t cursor = 0;
	wp6_text names[WP6_SEARCH_RECORDS_MAX];
	size_t record_count = 0;
	uint32_t spec_index = 0;
	size_t checked = 0;
	bool ready;
	wp6_text line;
	char message[256];

	iw_arena_init_growable(&arena, 16 * 1024);
	golden = iw_arena_alloc(&arena, WP6_SEARCH_GOLDEN_BYTES, 1);
	times = iw_arena_alloc(&arena, WP6_SEARCH_FIXTURE_TIMES_BYTES, 1);
	if (golden == NULL || times == NULL)
	{
		IW_TEST_CHECK(ctx, false);
		iw_arena_free(&arena);
		return;
	}
	golden_path = iw_arena_wstring(&arena,
	                               iw_utf8_to_wide(&arena, iw_string_cstr(IW2X_GOLDEN_DIR "/search/search.golden")));
	times_path = iw_arena_wstring(&arena,
	                              iw_utf8_to_wide(&arena, iw_string_cstr(IW2X_GOLDEN_DIR "/folder/fixture_times.txt")));
	fixture_dir = iw_arena_wstring(&arena, iw_utf8_to_wide(&arena, iw_string_cstr(IW2X_GOLDEN_DIR "/folder/fixture")));
	ready = golden_path.p != NULL && times_path.p != NULL && fixture_dir.p != NULL &&
	        wp6_read_file(golden_path.p, golden, WP6_SEARCH_GOLDEN_BYTES, &golden_length) &&
	        wp6_read_file(times_path.p, times, WP6_SEARCH_FIXTURE_TIMES_BYTES, &times_length) &&
	        iw_folder_workers_start() && iw_test_temp_folder(&folder) == IW_OK &&
	        wp6_make_fixture(folder, fixture_dir, times, times_length);
	if (ready)
	{
		iw_folder_set_sort(&app.folder, IW_SORT_NAME, true);
		ready = iw_folder_open(&app.folder, folder, &error) == IW_OK && wp6_wait_until_loaded(60000);
	}
	IW_TEST_CHECK(ctx, ready);
	words = iw_search_words_load();

	while (ready && wp6_next_line(golden, golden_length, &cursor, &line))
	{
		if (wp6_text_starts(line, "record "))
		{
			wp6_text f[8];
			ready = record_count < WP6_SEARCH_RECORDS_MAX && wp6_split(wp6_text_from(line, 7), '|', f, 8) == 8;
			if (ready) names[record_count++] = f[0];
		}
		else if (wp6_text_starts(line, "spec "))
		{
			iw_search_spec spec;
			bool expected[WP6_SEARCH_RECORDS_MAX];
			bool found[WP6_SEARCH_RECORDS_MAX];
			size_t look = cursor;
			wp6_text item;
			size_t r;
			size_t expected_count = 0;
			size_t actual_count;
			size_t i;
			bool same;

			ready = wp6_parse_spec(line, &spec, &arena);
			if (!ready) break;
			memset(expected, 0, sizeof expected);
			/* The golden's item lines for this spec follow its spec line: "item <spec> <record> <0|1>". */
			while (ready && wp6_next_line(golden, golden_length, &look, &item) && wp6_text_starts(item, "item "))
			{
				wp6_text f[3];
				uint64_t s = 0;
				uint64_t rec = 0;
				uint64_t v = 0;
				ready = wp6_split(wp6_text_from(item, 5), ' ', f, 3) == 3 && wp6_u64(f[0], &s) && wp6_u64(f[1], &rec) &&
				        wp6_u64(f[2], &v) && rec < record_count;
				if (ready && s == spec_index) expected[rec] = v != 0;
			}
			++spec_index;
			if (!ready) break;
			if (wp6_reads_a_date(&spec)) continue;

			ready = iw_folder_search_begin(&app.folder, IW_SEARCH_CURRENT, &spec, &error) == IW_OK &&
			        wp6_wait_while_searching(60000);
			if (!ready) break;
			++checked;

			for (r = WP6_SEARCH_FIXTURE_FIRST; r < record_count; ++r)
			{
				found[r] = false;
				if (expected[r]) ++expected_count;
			}
			actual_count = iw_folder_count(&app.folder);
			same = actual_count == expected_count;
			for (i = 0; same && i < actual_count; ++i)
			{
				iw_item result;
				bool matched = false;
				if (!iw_folder_item(&app.folder, i, &result))
				{
					same = false;
					break;
				}
				for (r = WP6_SEARCH_FIXTURE_FIRST; !matched && r < record_count; ++r)
				{
					if (expected[r] && !found[r] && wp6_name_is(result.name, names[r]))
					{
						found[r] = true;
						matched = true;
					}
				}
				same = matched;
			}
			ctx->checks++;
			if (!same)
			{
				(void)snprintf(message, sizeof message,
				               "the search over the fixture for spec %u (%.*ls) is not the golden's", spec_index - 1,
				               (int)spec.text.len, spec.text.p);
				iw_test_fail(ctx, message, __FILE__, __LINE__);
			}
		}
	}
	IW_TEST_CHECK(ctx, ready);
	IW_TEST_CHECK(ctx, checked >= 10);
	iw_arena_free(&arena);
}

static const iw_test_case iw2x_wp6_search_cases[] = {
	{"QueriesFiltersAndSpecsMatchTheLegacy", wp6_search_golden_matches_the_legacy},
	{"SearchOverTheFixtureMatchesTheGolden", wp6_search_over_the_fixture_matches_the_golden},
};

const iw_test_suite iw2x_wp6_search = IW_TEST_SUITE("search", iw2x_wp6_search_cases);
