/* ImageWalker 2.0, 2.2 and 2.3 in C: the search criteria and the text query (iw_search.h).

   The ports are of ViewModelSearch.cpp (CSearchNode, CSearchNodeList, SimpleMatch, Search::Spec::DoMatch) and UtilCore.h's
   CSearchNode declarations. Each function names the legacy function it follows. */

#include "iw_search.h"

#include "resource.h"

#include <wctype.h>

#define IW_SEARCH_DAY_TICKS                                                                                            \
	(UINT64_C(10000000) * 24 * 60 * 60) /* FILETIME ticks in a day (FileTime::SetDaysPrevious) */

/* ---- Helpers ----------------------------------------------------------------------------------------------------------- */

/* CString::Trim: white space at both ends. */
static iw_wstring search_trim(iw_wstring s)
{
	size_t b = 0;
	size_t e = s.len;
	while (b < e && iswspace(s.p[b])) ++b;
	while (e > b && iswspace(s.p[e - 1])) --e;
	return iw_wstring_make(s.p + b, e - b);
}

/* A copy of s in upper case (CString::MakeUpper). A copy that cannot be made is null, which the callers treat as no match. */
static iw_wstring search_upper(iw_arena* scratch, iw_wstring s)
{
	iw_wstring out = iw_arena_wstring(scratch, s);
	if (out.p == NULL) return out;
	iw_wslice upper = {(wchar_t*)out.p, out.len};
	iw_wslice_upper(upper);
	return out;
}

/* The next token of text: the next run of characters that are not delimiters, as CString::Tokenize returns them, skipping empty
   runs. *at is moved past the token and the delimiter that ends it. Returns false at the end. */
static bool search_next_token(iw_wstring text, const wchar_t* delimiters, size_t* at, iw_wstring* token)
{
	size_t i = *at;
	while (i < text.len && wcschr(delimiters, text.p[i]) != NULL) ++i;
	if (i >= text.len)
	{
		*at = text.len;
		return false;
	}
	size_t e = i;
	while (e < text.len && wcschr(delimiters, text.p[e]) == NULL) ++e;
	*token = iw_wstring_make(text.p + i, e - i);
	*at = e + 1;
	return true;
}

/* SimpleMatchElement: a pattern with '*' (any run) and '?' (any one character) matched against the whole of obj. The iterative
   form keeps one restart point, so a pattern of many stars cannot run away. */
static bool search_element_match(iw_wstring expr, iw_wstring obj)
{
	size_t e = 0;
	size_t o = 0;
	bool has_star = false;
	size_t star_e = 0;
	size_t resume_o = 0;

	while (o < obj.len)
	{
		if (e < expr.len && expr.p[e] == L'*')
		{
			star_e = ++e;
			resume_o = o;
			has_star = true;
		}
		else if (e < expr.len && (expr.p[e] == L'?' || expr.p[e] == obj.p[o]))
		{
			++e;
			++o;
		}
		else if (has_star)
		{
			e = star_e;
			o = ++resume_o;
		}
		else
		{
			return false;
		}
	}

	while (e < expr.len && expr.p[e] == L'*') ++e;
	return e == expr.len;
}

/* SimpleMatch2: the pattern (already upper case) matches one of the words of the source (upper case). Words split on the characters
   the legacy's SimpleMatch2 lists. */
static bool search_words_match(iw_wstring pattern, iw_wstring source_upper)
{
	static const wchar_t delimiters[] = L" ,\t\r\n[]{}().";
	size_t at = 0;
	iw_wstring token;
	while (search_next_token(source_upper, delimiters, &at, &token))
	{
		if (search_element_match(pattern, token)) return true;
	}
	return false;
}

/* ---- The words of the text query --------------------------------------------------------------------------------------- */

iw_search_words iw_search_words_load(void)
{
	static wchar_t and_text[32];
	static wchar_t or_text[32];
	static wchar_t not_text[32];
	const HMODULE module = GetModuleHandleW(NULL);
	iw_search_words words;

	const int a = LoadStringW(module, IDS_AND, and_text, 32);
	const int o = LoadStringW(module, IDS_OR, or_text, 32);
	const int n = LoadStringW(module, IDS_NOT, not_text, 32);
	words.and_word = iw_wstring_make(and_text, a > 0 ? (size_t)a : 0);
	words.or_word = iw_wstring_make(or_text, o > 0 ? (size_t)o : 0);
	words.not_word = iw_wstring_make(not_text, n > 0 ? (size_t)n : 0);
	return words;
}

/* ---- Parsing the text query ----------------------------------------------------------------------------------------------- */

/* The operators collected before a term (the legacy's strPrefix). Each operator is applied as ParseFromString(prefix, text) applies
   the tokens of the prefix: AND and + clear OR, OR and ; set it, and NOT, - and ! set NOT. */
typedef struct search_prefix
{
	bool any;    /* an operator was collected: the legacy's strPrefix is not empty */
	bool or_set; /* the last operator that touches OR was an OR */
	bool not_set;
} search_prefix;

static void prefix_apply(search_prefix* prefix, iw_wstring token, const iw_search_words* words)
{
	if (iw_wstring_eq_ci(token, words->and_word) || iw_wstring_eq_ci(token, IW_WSTR("+")))
	{
		prefix->any = true;
		prefix->or_set = false;
	}
	else if (iw_wstring_eq_ci(token, words->or_word) || iw_wstring_eq_ci(token, IW_WSTR(";")))
	{
		prefix->any = true;
		prefix->or_set = true;
	}
	else if (iw_wstring_eq_ci(token, words->not_word) || iw_wstring_eq_ci(token, IW_WSTR("-")) ||
	         iw_wstring_eq_ci(token, IW_WSTR("!")))
	{
		prefix->any = true;
		prefix->not_set = true;
	}
}

/* A word is an operator when, typed separately, it would be collected as one (the legacy's space case). */
static bool prefix_is_operator_word(iw_wstring word, const iw_search_words* words)
{
	return iw_wstring_eq_ci(word, words->and_word) || iw_wstring_eq_ci(word, words->or_word) ||
	       iw_wstring_eq_ci(word, words->not_word) || iw_wstring_eq_ci(word, IW_WSTR("!")) ||
	       iw_wstring_eq_ci(word, IW_WSTR(";")) || iw_wstring_eq_ci(word, IW_WSTR("+")) ||
	       iw_wstring_eq_ci(word, IW_WSTR("-"));
}

/* Makes a term of word, with the operators collected before it (CSearchNode::ParseFromString(prefix, text)), and clears them. */
static void query_add_term(iw_arena* a, iw_search_node* nodes, size_t* count, search_prefix* prefix, iw_wstring word,
                           bool* failed)
{
	const iw_wstring text = search_trim(word);
	iw_search_node* node = &nodes[*count];
	node->text = iw_arena_wstring(a, text);
	node->upper = search_upper(a, text);
	if (node->text.p == NULL || node->upper.p == NULL)
	{
		*failed = true;
		return;
	}
	node->se = (prefix->or_set ? IW_SEARCH_NODE_OR : 0u) | (prefix->not_set ? IW_SEARCH_NODE_NOT : 0u);
	++*count;
	*prefix = (search_prefix){false, false, false};
}

iw_status iw_search_query_parse(iw_arena* a, const iw_search_words* words, iw_wstring text, iw_search_query* out)
{
	bool failed = false;
	size_t count = 0;
	bool in_quotes = false;
	size_t word_len = 0;
	search_prefix prefix = {false, false, false};

	out->nodes = NULL;
	out->count = 0;
	/* A term is at least one character, so there are never more terms than characters plus one. */
	iw_search_node* nodes = (iw_search_node*)iw_arena_array(a, text.len + 1, sizeof(iw_search_node), sizeof(void*));
	wchar_t* word = (wchar_t*)iw_arena_array(a, text.len + 1, sizeof(wchar_t), sizeof(wchar_t));
	if (nodes == NULL || word == NULL) return IW_RESOURCE_LIMIT;

	for (size_t i = 0; i < text.len; ++i)
	{
		const wchar_t ch = text.p[i];

		/* Inside quotes nothing splits: the closing quote ends them, and is kept in the word like the others. */
		if (in_quotes)
		{
			word[word_len++] = ch;
			in_quotes = ch != L'\'' && ch != L'\"';
			continue;
		}

		switch (ch)
		{
		case L' ':
		case L'\t':
			if (word_len != 0)
			{
				const iw_wstring w = iw_wstring_make(word, word_len);
				if (prefix_is_operator_word(w, words)) prefix_apply(&prefix, w, words);
				else query_add_term(a, nodes, &count, &prefix, w, &failed);
				word_len = 0;
			}
			break;

		case L'+':
		case L'-':
		case L';':
			if (word_len != 0)
			{
				/* A ';' with nothing before it reads as OR, as the legacy's strPrefix = IDS_OR does. */
				if (ch == L';' && !prefix.any) prefix_apply(&prefix, words->or_word, words);
				query_add_term(a, nodes, &count, &prefix, iw_wstring_make(word, word_len), &failed);
				word_len = 0;
			}
			prefix_apply(&prefix, iw_wstring_make(&text.p[i], 1), words);
			break;

		case L'\'':
		case L'\"':
			in_quotes = true;
			word[word_len++] = ch;
			break;

		default: word[word_len++] = ch; break;
		}
	}

	if (word_len != 0) query_add_term(a, nodes, &count, &prefix, iw_wstring_make(word, word_len), &failed);
	if (failed) return IW_RESOURCE_LIMIT;

	out->nodes = nodes;
	out->count = count;
	return IW_OK;
}

bool iw_search_query_match(iw_arena* scratch, const iw_search_query* query, iw_wstring field)
{
	bool total = false;
	bool first = true;

	if (query->count == 0) return false;
	const iw_wstring upper = search_upper(scratch, field);
	if (upper.p == NULL) return false;

	for (size_t i = 0; i < query->count; ++i)
	{
		const iw_search_node* node = &query->nodes[i];
		bool match = search_words_match(node->upper, upper);

		if ((node->se & IW_SEARCH_NODE_NOT) != 0) match = !match;

		if (first)
		{
			total = match;
			first = false;
		}
		else if ((node->se & IW_SEARCH_NODE_OR) != 0)
		{
			total = total || match;
		}
		else
		{
			total = total && match;
		}
	}
	return total;
}

/* ---- File-name patterns --------------------------------------------------------------------------------------------------- */

bool iw_search_name_match(iw_arena* scratch, iw_wstring filter, iw_wstring name)
{
	static const wchar_t delimiters[] = L";";
	const iw_wstring name_upper = search_upper(scratch, name);
	const iw_wstring filter_upper = search_upper(scratch, filter);
	size_t at = 0;
	iw_wstring token;

	if (name_upper.p == NULL || filter_upper.p == NULL) return false;

	while (search_next_token(filter_upper, delimiters, &at, &token))
	{
		const iw_wstring entry = search_trim(token);
		bool plain = true;
		for (size_t i = 0; i < token.len; ++i)
		{
			if (token.p[i] == L'*' || token.p[i] == L'?')
			{
				plain = false;
				break;
			}
		}

		if (plain)
		{
			/* A plain word matches anywhere in the name: "*" + word + "*". A blank segment gives "**", which matches any name. */
			const size_t total = entry.len + 2;
			wchar_t* wild = (wchar_t*)iw_arena_array(scratch, total, sizeof(wchar_t), sizeof(wchar_t));
			if (wild == NULL) return false;
			wild[0] = L'*';
			if (entry.len != 0) memcpy(wild + 1, entry.p, entry.len * sizeof(wchar_t));
			wild[total - 1] = L'*';
			if (search_element_match(iw_wstring_make(wild, total), name_upper)) return true;
		}
		else if (search_element_match(entry, name_upper))
		{
			return true;
		}
	}
	return false;
}

/* ---- The criteria ------------------------------------------------------------------------------------------------------------ */

uint64_t iw_search_now(void)
{
	SYSTEMTIME st;
	FILETIME ft;
	GetSystemTime(&st);
	SystemTimeToFileTime(&st, &ft);
	return ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
}

/* Search::Spec::IsSizeMatch: strictly larger, or strictly smaller, than the size in kilobytes. */
static bool search_size_match(const iw_search_spec* spec, uint64_t size)
{
	const uint64_t kb = spec->size_kb > 0 ? (uint64_t)spec->size_kb : 0;
	const uint64_t limit = kb * 1024u;
	if (spec->size_option == IW_SEARCH_AT_LEAST) return size > limit;
	return size < limit;
}

/* Search::Spec::IsDateModified: the file was written after now less the days (FileTime::SetDaysPrevious, then Compare < 0). */
static bool search_modified_match(const iw_search_spec* spec, uint64_t now, uint64_t last_write)
{
	uint64_t from = now;
	const int32_t days = spec->number_of_days;
	if (days >= 0)
	{
		const uint64_t delta = (uint64_t)days * IW_SEARCH_DAY_TICKS;
		from = from > delta ? from - delta : 0;
	}
	else
	{
		from += (uint64_t)(-(int64_t)days) * IW_SEARCH_DAY_TICKS;
	}
	return from < last_write;
}

/* Search::Spec::IsDateTaken: the year and month of the FILETIME as the legacy's GetYear and GetMonth read them (UTC), and the month
   is any when the spec's month is 0. An empty date reads as 1601, which no year in the list matches. */
static bool search_taken_match(const iw_search_spec* spec, uint64_t taken)
{
	SYSTEMTIME st;
	FILETIME ft;
	ft.dwLowDateTime = (DWORD)(taken & 0xFFFFFFFFu);
	ft.dwHighDateTime = (DWORD)(taken >> 32);
	if (!FileTimeToSystemTime(&ft, &st)) return false;
	if (st.wYear != spec->year) return false;
	return spec->month == 0 || spec->month == st.wMonth;
}

bool iw_search_prefilter(iw_arena* scratch, const iw_search_spec* spec, const iw_search_fields* fields, uint64_t now,
                         bool* name_match, bool* did)
{
	*name_match = false;
	*did = false;
	if (spec->text.len != 0) *name_match = iw_search_name_match(scratch, spec->text, fields->name);

	if (spec->size_enabled)
	{
		if (!search_size_match(spec, fields->size)) return false;
		*did = true;
	}
	if (spec->modified_enabled)
	{
		if (!search_modified_match(spec, now, fields->last_write)) return false;
		*did = true;
	}
	return true;
}

bool iw_search_postfilter(iw_arena* scratch, const iw_search_spec* spec, const iw_search_query* query,
                          const iw_search_fields* fields, bool name_match, bool* did)
{
	if (spec->only_images)
	{
		if (!fields->is_image) return false;
		*did = true;
	}
	if (spec->taken_enabled)
	{
		if (!search_taken_match(spec, fields->date_taken)) return false;
		*did = true;
	}
	if (spec->text.len != 0)
	{
		/* IsTextMatch: the words must match the title, the tags or the description, each field read on its own. */
		const bool text_match = iw_search_query_match(scratch, query, fields->title) ||
		                        iw_search_query_match(scratch, query, fields->tags) ||
		                        iw_search_query_match(scratch, query, fields->description);
		if (!name_match && !text_match) return false;
		*did = true;
	}
	return true;
}

bool iw_search_matches(iw_arena* scratch, const iw_search_spec* spec, const iw_search_query* query,
                       const iw_search_fields* fields, uint64_t now)
{
	bool name_match;
	bool did_before;
	bool did_after = false;

	if (!iw_search_prefilter(scratch, spec, fields, now, &name_match, &did_before)) return false;
	if (!iw_search_postfilter(scratch, spec, query, fields, name_match, &did_after)) return false;
	return did_before || did_after;
}
