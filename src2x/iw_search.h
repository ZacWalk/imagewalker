/* ImageWalker 2.0, 2.2 and 2.3 in C: what a search matches on - the criteria, the file-name patterns and the text query.

   The legacy Search::Spec (ViewModelSearch.h) and CSearchNodeList (UtilCore.h, ViewModelSearch.cpp) are ported with their
   rules. The text box is read two ways, as the legacy reads it: as file-name patterns, where ';' separates alternatives and
   '*' and '?' are wildcards, and as the metadata query, where words combine with AND, OR and NOT (the localised words of the
   release, and +, ;, -, !). A query is parsed once per search (iw_search_query_parse) and matched against each field of each
   item (iw_search_query_match). Nothing here touches the shell or a file; iw_folder_workers.c reads what the criteria need.
   The implementation is iw_search.c. */

#ifndef IW_SEARCH_H
#define IW_SEARCH_H

#include "iw_base.h"
#include "iw_sys.h"
#include "iw_text.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* The scope of a search: the folder that is open, and below it; or My Pictures, and below it. */
typedef enum iw_search_type
{
	IW_SEARCH_CURRENT,
	IW_SEARCH_MY_PICTURES
} iw_search_type;

/* The criteria (Search::Spec). Enabled criteria are ANDed; with none enabled and no text nothing matches. */
typedef struct iw_search_spec
{
	iw_wstring text;  /* the file-name patterns and the metadata query, which the same box gives */
	bool only_images; /* only pictures the program decodes */
	bool size_enabled;
	int32_t size_option; /* IW_SEARCH_AT_LEAST or IW_SEARCH_AT_MOST */
	int32_t size_kb;     /* the size in kilobytes, 1024 bytes each */
	bool modified_enabled;
	int32_t number_of_days; /* modified within this many days before now */
	bool taken_enabled;
	int32_t month; /* 0: any month, else 1 to 12 */
	int32_t year;  /* the year the picture was taken in, by the clock it shows */
} iw_search_spec;

enum
{
	IW_SEARCH_AT_LEAST = 0,
	IW_SEARCH_AT_MOST = 1
};

/* The words of the text query: the release's AND, OR and NOT. Loaded from the running program's string table. */
typedef struct iw_search_words
{
	iw_wstring and_word;
	iw_wstring or_word;
	iw_wstring not_word;
} iw_search_words;

/* The words the running release shows for AND, OR and NOT (IDS_AND, IDS_OR, IDS_NOT), copied into the module's strings. */
iw_search_words iw_search_words_load(void);

/* One term of a text query: its text as the user typed it (trimmed), its upper-case form, and how it joins the terms before
   it. */
#define IW_SEARCH_NODE_OR 0x1u
#define IW_SEARCH_NODE_NOT 0x2u
typedef struct iw_search_node
{
	iw_wstring text;
	iw_wstring upper;
	uint32_t se; /* IW_SEARCH_NODE_OR, IW_SEARCH_NODE_NOT, or 0 for AND */
} iw_search_node;

typedef struct iw_search_query
{
	iw_search_node* nodes; /* in the arena the parse was given */
	size_t count;
} iw_search_query;

/* Parses a query text into its terms (CSearchNodeList::ParseFromString). Words split on spaces and tabs; quotes stay in the
   word; the operator words and +, -, ! and ; combine the terms that follow. The terms are copied into a. */
iw_status iw_search_query_parse(iw_arena* a, const iw_search_words* words, iw_wstring text, iw_search_query* out);
/* Whether the field's words satisfy the terms: each term matches a whole word (or a word with wildcards), and the terms combine
   left to right with no precedence (CSearchNodeList::Match). An empty query matches nothing. */
bool iw_search_query_match(iw_arena* scratch, const iw_search_query* query, iw_wstring field);

/* The file-name patterns of a text box against a file name (IW::SimpleMatch): ';' separates alternatives, a plain word
   matches anywhere in the name, and a pattern with '*' or '?' matches the whole name. Case is ignored. */
bool iw_search_name_match(iw_arena* scratch, iw_wstring filter, iw_wstring name);

/* The facts of one item the criteria read. The metadata fields are empty when the picture has none, or was not decoded. */
typedef struct iw_search_fields
{
	iw_wstring name;     /* the file name */
	uint64_t size;       /* bytes */
	uint64_t last_write; /* FILETIME of the last write */
	uint64_t date_taken; /* FILETIME the picture was taken, 0 when it states none */
	bool is_image;       /* the picture decoded: the program shows it as an image */
	iw_wstring title;
	iw_wstring tags;
	iw_wstring description;
} iw_search_fields;

/* The criteria that need no picture: the file-name patterns, the size and the date modified, judged against now. name_match
   receives whether the text matched the name, which the full match reuses. did receives whether an enabled criterion passed.
   Returns false when a criterion refuses the item, so the caller need not decode it. */
bool iw_search_prefilter(iw_arena* scratch, const iw_search_spec* spec, const iw_search_fields* fields, uint64_t now,
                         bool* name_match, bool* did);
/* The criteria that read the picture, after prefilter has passed: only images, the date taken and the metadata text. */
bool iw_search_postfilter(iw_arena* scratch, const iw_search_spec* spec, const iw_search_query* query,
                          const iw_search_fields* fields, bool name_match, bool* did);
/* The whole match of Search::Spec::DoMatch for an item whose fields are known. */
bool iw_search_matches(iw_arena* scratch, const iw_search_spec* spec, const iw_search_query* query,
                       const iw_search_fields* fields, uint64_t now);

/* The current time as a FILETIME (GetSystemTime, as the legacy's FileTime::Now). */
uint64_t iw_search_now(void);

#ifdef __cplusplus
}
#endif

#endif
