/* ImageWalker 2.0, 2.2 and 2.3 in C: the General values and the lists of an image's metadata (iw_meta.h).

   The General values are the legacy's ImageMetaData getters (Legacy.h): each comes from XMP when the packet has it and from IPTC
   otherwise. XMP is read through libfiles' XMP parser with the legacy's rules: a simple value, an array's items joined with "; "
   (an item that holds the separator is quoted), and an alt-text entry's value for English, as libfiles' localized lookup answers
   it. IPTC is the IIM datasets of record 2 in order, joined with "; ", from the IPTC block (a bare IIM stream, or a Photoshop-signed
   block's 8BIM 0x0404 resource). A struct-valued XMP property is not composed as the legacy composes it: no General field is a
   struct in XMP, so such a property falls back to IIM.

   The lists are the rows of the legacy's MetadataIPTC, MetadataXMP and MetadataExif Load functions: IPTC by section, XMP by its
   schema's section, EXIF by directory (libfiles' listings for XMP and EXIF).

   The Details values are the same getters for the other fields of the Details page. The camera values are the legacy's
   CameraSettings, read from the EXIF block through libfiles' EXIF reader and converted as the legacy's Exif::Parse converts them. */

#include "iw_meta.h"

#include "libfiles/exif.h"
#include "libfiles/exif_listing.h"
#include "libfiles/properties.h"
#include "libfiles/xmp.h"

#include <limits.h>
#include <math.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

#define IW_META_SCHEMA_DC "http://purl.org/dc/elements/1.1/"
#define IW_META_SCHEMA_PHOTOSHOP "http://ns.adobe.com/photoshop/1.0/"
#define IW_META_IIM_RECORD 2
#define IW_META_PHOTOSHOP_IIM 0x0404

static dd_string iw_meta_lf(const char* text)
{
	return dd_string_cstr(text);
}

static bool iw_meta_blank(uint8_t c)
{
	return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v' || c == 0;
}

/* The text without leading and trailing whitespace and NULs. */
static iw_view_u8 iw_meta_trim(iw_view_u8 text)
{
	size_t a = 0, b = text.len;

	while (a < b && iw_meta_blank(text.p[a])) ++a;
	while (b > a && iw_meta_blank(text.p[b - 1])) --b;
	return iw_view_u8_make(text.p != NULL ? text.p + a : NULL, b - a);
}

/* Copies UTF-8 text into arena as UTF-16. Text that is not UTF-8 is read as Latin-1, the IIM's other usual charset. */
static bool iw_meta_store(iw_arena* arena, iw_view_u8 text, iw_wstring* out)
{
	int n;
	wchar_t* wide;
	size_t i;

	*out = iw_wstring_make(NULL, 0);
	if (text.len == 0) return true;
	if (text.len > INT_MAX) return false;
	n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (LPCCH)text.p, (int)text.len, NULL, 0);
	if (n > 0)
	{
		wide = iw_arena_alloc_uninit(arena, ((size_t)n + 1) * sizeof(wchar_t), sizeof(wchar_t));
		if (wide == NULL) return false;
		MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (LPCCH)text.p, (int)text.len, wide, n);
		wide[n] = L'\0';
		*out = iw_wstring_make(wide, (size_t)n);
		return true;
	}
	wide = iw_arena_alloc_uninit(arena, (text.len + 1) * sizeof(wchar_t), sizeof(wchar_t));
	if (wide == NULL) return false;
	for (i = 0; i < text.len; ++i) wide[i] = text.p[i];
	wide[text.len] = L'\0';
	*out = iw_wstring_make(wide, text.len);
	return true;
}

/* The XMP packet, parsed; null when there is none or it does not parse. */
static lf_xmp_meta* iw_meta_parse_xmp(iw_view_u8 packet)
{
	lf_xmp_meta* meta = NULL;
	dd_string text;

	if (packet.len == 0 || lf_xmp_meta_create(iw_dd_allocator(), &meta) != DD_OK) return NULL;
	text = dd_string_make(packet.p, packet.len);
	if (!lf_xmp_meta_parse(meta, text))
	{
		lf_xmp_meta_destroy(meta, iw_dd_allocator());
		return NULL;
	}
	return meta;
}

/* The legacy's MetadataXMP::Read: a value that is not an array, trimmed; false when it is absent or empty. */
static bool iw_meta_xmp_read(lf_xmp_meta* meta, const char* schema, const char* name, iw_view_u8* value)
{
	lf_xmp_option options = 0;
	dd_string text;

	memset(&text, 0, sizeof text);
	if (meta == NULL || !lf_xmp_get_property(meta, iw_meta_lf(schema), iw_meta_lf(name), &text, &options)) return false;
	if (lf_xmp_is_array(options)) return false;
	*value = iw_meta_trim(iw_view_u8_make(text.p, text.len));
	return value->len != 0;
}

/* An item holding "; " is quoted, as the legacy's Join quotes it so the join stays reversible. */
static bool iw_meta_has_separator(iw_view_u8 text)
{
	size_t i;

	for (i = 0; i + 1 < text.len; ++i)
	{
		if (text.p[i] == ';' && text.p[i + 1] == ' ') return true;
	}
	return false;
}

/* The legacy's MetadataXMP::ReadArray: the items of an array joined with "; ", an item holding the separator quoted; a
   simple value as it is. False when it is absent or empty. The joined text is built in arena. */
static bool iw_meta_xmp_array(lf_xmp_meta* meta, const char* schema, const char* name, iw_arena* arena,
                              iw_view_u8* value, bool* failed)
{
	lf_xmp_option options = 0;
	dd_string text;
	int count, i;
	size_t total = 0;
	uint8_t* joined;
	size_t used = 0;

	memset(&text, 0, sizeof text);
	*value = iw_view_u8_make(NULL, 0);
	if (meta == NULL || !lf_xmp_get_property(meta, iw_meta_lf(schema), iw_meta_lf(name), &text, &options)) return false;
	if (lf_xmp_is_simple(options))
	{
		*value = iw_meta_trim(iw_view_u8_make(text.p, text.len));
		return value->len != 0;
	}
	if (!lf_xmp_is_array(options)) return false; /* a struct: not composed (see the file comment) */

	count = lf_xmp_count_array_items(meta, iw_meta_lf(schema), iw_meta_lf(name));
	for (i = 1; i <= count; ++i)
	{
		dd_string item;
		lf_xmp_option item_options = 0;

		memset(&item, 0, sizeof item);
		if (!lf_xmp_get_array_item(meta, iw_meta_lf(schema), iw_meta_lf(name), i, &item, &item_options)) continue;
		total += iw_meta_trim(iw_view_u8_make(item.p, item.len)).len + 4; /* room for the separator and the quotes */
	}
	if (total == 0) return false;
	joined = iw_arena_alloc_uninit(arena, total, 1);
	if (joined == NULL)
	{
		*failed = true;
		return false;
	}
	for (i = 1; i <= count; ++i)
	{
		dd_string item;
		lf_xmp_option item_options = 0;
		iw_view_u8 part;

		memset(&item, 0, sizeof item);
		if (!lf_xmp_get_array_item(meta, iw_meta_lf(schema), iw_meta_lf(name), i, &item, &item_options)) continue;
		part = iw_meta_trim(iw_view_u8_make(item.p, item.len));
		if (i > 1)
		{
			joined[used++] = ';';
			joined[used++] = ' ';
		}
		if (iw_meta_has_separator(part))
		{
			joined[used++] = '"';
			memcpy(joined + used, part.p, part.len);
			used += part.len;
			joined[used++] = '"';
		}
		else
		{
			memcpy(joined + used, part.p, part.len);
			used += part.len;
		}
	}
	if (used == 0) return false;
	*value = iw_view_u8_make(joined, used);
	return true;
}

/* The legacy's MetadataXMP::ReadAltText: the English value, else the default, else the first; found when the property is an
   alt text entry, even when its value is empty. */
static bool iw_meta_xmp_alt(lf_xmp_meta* meta, const char* schema, const char* name, iw_view_u8* value)
{
	lf_xmp_option options = 0;
	dd_string text, actual;
	dd_string none;

	memset(&text, 0, sizeof text);
	memset(&actual, 0, sizeof actual);
	memset(&none, 0, sizeof none);
	if (meta == NULL || !lf_xmp_get_property(meta, iw_meta_lf(schema), iw_meta_lf(name), &text, &options) ||
	    !lf_xmp_is_alt_text(options))
		return false;
	options = 0;
	if (!lf_xmp_get_localized_text(meta, iw_meta_lf(schema), iw_meta_lf(name), none, iw_meta_lf("en"), &actual, &text,
	                               &options))
		return false;
	*value = iw_meta_trim(iw_view_u8_make(text.p, text.len));
	return true;
}

/* The IIM stream the IPTC block holds, as the legacy's MetadataIPTC::GetIim reads it: the block itself when it is a bare IIM
   stream, or the 8BIM 0x0404 resource of a Photoshop-signed block. A JPEG's APP13 arrives as the Photoshop kind, which the
   General values never read: the legacy does not read it either. */
static iw_view_u8 iw_meta_iim_source(const iw_image* image)
{
	const iw_view_u8 block = image->metadata[IW_META_IPTC];
	size_t pos = 14;

	if (block.len != 0 && block.p[0] == 0x1C) return block;
	if (block.len < 14 || memcmp(block.p, "Photoshop 3.0\0", 14) != 0) return iw_view_u8_make(NULL, 0);
	while (pos + 12 <= block.len && memcmp(block.p + pos, "8BIM", 4) == 0)
	{
		const uint16_t id = (uint16_t)((block.p[pos + 4] << 8) | block.p[pos + 5]);
		const size_t name_field = 1 + (size_t)block.p[pos + 6] + ((1 + (size_t)block.p[pos + 6]) & 1u);
		size_t at = pos + 6 + name_field;
		uint32_t size;

		if (at + 4 > block.len) break;
		size = ((uint32_t)block.p[at] << 24) | ((uint32_t)block.p[at + 1] << 16) | ((uint32_t)block.p[at + 2] << 8) |
		       (uint32_t)block.p[at + 3];
		at += 4;
		if (size > block.len - at) break;
		if (id == IW_META_PHOTOSHOP_IIM) return iw_view_u8_make(block.p + at, size);
		pos = at + size + (size & 1u);
	}
	return iw_view_u8_make(NULL, 0);
}

/* Reads the next IIM dataset: its record, dataset number and value. False at the end of the stream or on damage. */
static bool iw_meta_iim_next(iw_reader* r, uint8_t* record, uint8_t* dataset, iw_view_u8* value)
{
	size_t size;

	if (iw_reader_left(r) < 5 || iw_read_u8(r) != 0x1C) return false;
	*record = iw_read_u8(r);
	*dataset = iw_read_u8(r);
	size = iw_read_u16be(r);
	if ((size & 0x8000u) != 0)
	{
		size_t bytes = size & 0x7FFFu;

		size = 0;
		while (bytes-- != 0 && !r->failed) size = (size << 8) | iw_read_u8(r);
	}
	*value = iw_read_bytes(r, size);
	return !r->failed;
}

/* The legacy's MetadataIPTC::Read of IIM dataset (IW_META_IIM_RECORD, number): its values in order, joined with "; " where the text
   so far is not empty, and untrimmed. False when the dataset is absent; value is then empty. The text is copied into arena. */
static bool iw_meta_iim_text(iw_view_u8 iim, uint8_t number, iw_arena* arena, iw_view_u8* value, bool* failed)
{
	iw_reader r;
	uint8_t record, dataset;
	iw_view_u8 part;
	size_t total = 0, used = 0;
	bool present = false;
	uint8_t* joined;

	*value = iw_view_u8_make(NULL, 0);
	r = iw_reader_make(iim);
	while (iw_meta_iim_next(&r, &record, &dataset, &part))
	{
		if (record != IW_META_IIM_RECORD || dataset != number) continue;
		present = true;
		if (total != 0) total += 2;
		total += part.len;
	}
	if (!present || total == 0) return present;
	joined = iw_arena_alloc_uninit(arena, total, 1);
	if (joined == NULL)
	{
		*failed = true;
		return false;
	}
	r = iw_reader_make(iim);
	while (iw_meta_iim_next(&r, &record, &dataset, &part))
	{
		if (record != IW_META_IIM_RECORD || dataset != number) continue;
		if (used != 0)
		{
			joined[used++] = ';';
			joined[used++] = ' ';
		}
		if (part.len != 0) memcpy(joined + used, part.p, part.len);
		used += part.len;
	}
	*value = iw_view_u8_make(joined, used);
	return true;
}

static iw_status iw_meta_fail(iw_error* error)
{
	iw_error_set(error, IW_RESOURCE_LIMIT, "Not enough memory to read the metadata.");
	return IW_RESOURCE_LIMIT;
}

/* One General value: the XMP reader's answer when it has one, else the IIM dataset's, copied into arena as UTF-16. */
typedef enum iw_meta_source
{
	IW_META_FROM_READ,  /* XMP: a simple value */
	IW_META_FROM_ARRAY, /* XMP: an array, joined */
	IW_META_FROM_ALT    /* XMP: an alt-text entry */
} iw_meta_source;

static iw_status iw_meta_field(lf_xmp_meta* xmp, iw_view_u8 iim, const char* schema, const char* name,
                               iw_meta_source how, uint8_t iim_dataset, iw_arena* arena, iw_wstring* out,
                               iw_error* error)
{
	iw_view_u8 value = iw_view_u8_make(NULL, 0);
	bool found = false, failed = false;

	switch (how)
	{
	case IW_META_FROM_READ: found = iw_meta_xmp_read(xmp, schema, name, &value); break;
	case IW_META_FROM_ARRAY: found = iw_meta_xmp_array(xmp, schema, name, arena, &value, &failed); break;
	case IW_META_FROM_ALT: found = iw_meta_xmp_alt(xmp, schema, name, &value); break;
	}
	if (failed) return iw_meta_fail(error);
	if (!found)
	{
		(void)iw_meta_iim_text(iim, iim_dataset, arena, &value, &failed);
		if (failed) return iw_meta_fail(error);
	}
	if (!iw_meta_store(arena, value, out)) return iw_meta_fail(error);
	return IW_OK;
}

/* ---- The lists the property pages show: the legacy's MetadataIPTC, MetadataXMP and MetadataExif Load functions -------- */

#define IW_META_COUNT_OF(array) (sizeof(array) / sizeof((array)[0]))

typedef struct iw_meta_name
{
	int number;
	const wchar_t* name;
} iw_meta_name;

/* The IPTC dataset names of the legacy's g_iptc_tags, by dataset number. A dataset it does not name is "IPTC:2:<number>". */
static const iw_meta_name iw_meta_iptc_names[] = {
	{0, L"Record Version"},
	{5, L"Object Name"},
	{7, L"Edit Status"},
	{8, L"Editorial Update"},
	{10, L"Urgency"},
	{12, L"Subject Reference"},
	{15, L"Category"},
	{20, L"Supplemental Category"},
	{22, L"Fixture Identifier"},
	{25, L"Keywords"},
	{26, L"Content Location Code"},
	{27, L"Content Location Name"},
	{30, L"Release Date"},
	{35, L"Release Time"},
	{37, L"Expiration Date"},
	{38, L"Expiration Time"},
	{40, L"Special Instructions"},
	{42, L"Action Advised"},
	{45, L"Reference Service"},
	{47, L"Reference Date"},
	{50, L"Reference Number"},
	{55, L"Date Created"},
	{60, L"Time Created"},
	{62, L"Digital Creation Date"},
	{63, L"Digital Creation Time"},
	{65, L"Originating Program"},
	{70, L"Program Version"},
	{75, L"Object Cycle"},
	{80, L"By-Line"},
	{85, L"By-Line Title"},
	{90, L"City"},
	{92, L"Sub-Location"},
	{95, L"Province/State"},
	{100, L"Country/Primary Location Code"},
	{101, L"Country/Primary Location Name"},
	{103, L"Original Transmission Reference"},
	{105, L"Headline"},
	{110, L"Credit"},
	{115, L"Source"},
	{116, L"Copyright Notice"},
	{118, L"Contact"},
	{120, L"Caption/Abstract"},
	{122, L"Writer/Editor"},
	{125, L"Rasterized Caption"},
	{130, L"Image Type"},
	{131, L"Image Orientation"},
	{135, L"Language Identifier"},
};

typedef struct iw_meta_group
{
	const wchar_t* title;
	const int* records;
	size_t count;
} iw_meta_group;

static const int iw_meta_records_caption[] = {120, 122, 105, 40};
static const int iw_meta_records_keywords[] = {25, 15, 20};
static const int iw_meta_records_credits[] = {80, 85, 110, 115};
static const int iw_meta_records_origin[] = {5, 55, 60, 62, 63, 65, 70, 75, 90, 92, 95, 100, 101, 103};
static const int iw_meta_records_copyright[] = {116, 118};
static const int iw_meta_records_editorial[] = {7, 8, 10, 12, 22, 26, 27, 30, 35, 37, 38, 42, 45, 47, 50};
static const int iw_meta_records_image[] = {130, 131, 135};

/* The sections of the IPTC list in the order the legacy shows them. A record shows under the first section that names it. */
static const iw_meta_group iw_meta_groups[] = {
	{L"Caption", iw_meta_records_caption, IW_META_COUNT_OF(iw_meta_records_caption)},
	{L"Keywords and Categories", iw_meta_records_keywords, IW_META_COUNT_OF(iw_meta_records_keywords)},
	{L"Credits", iw_meta_records_credits, IW_META_COUNT_OF(iw_meta_records_credits)},
	{L"Origin", iw_meta_records_origin, IW_META_COUNT_OF(iw_meta_records_origin)},
	{L"Copyright", iw_meta_records_copyright, IW_META_COUNT_OF(iw_meta_records_copyright)},
	{L"Editorial", iw_meta_records_editorial, IW_META_COUNT_OF(iw_meta_records_editorial)},
	{L"Image", iw_meta_records_image, IW_META_COUNT_OF(iw_meta_records_image)},
};

static iw_wstring iw_meta_wide(const wchar_t* text)
{
	return iw_wstring_make(text, wcslen(text));
}

static bool iw_meta_contains(const uint8_t* values, size_t count, uint8_t value)
{
	size_t i;

	for (i = 0; i < count; ++i)
	{
		if (values[i] == value) return true;
	}
	return false;
}

/* The distinct record-2 dataset numbers of an IIM stream, in order of first appearance. numbers holds 256 bytes at most. */
static size_t iw_meta_iim_numbers(iw_view_u8 iim, uint8_t* numbers)
{
	iw_reader r = iw_reader_make(iim);
	uint8_t record, dataset;
	iw_view_u8 part;
	size_t count = 0;

	while (iw_meta_iim_next(&r, &record, &dataset, &part))
	{
		if (record != IW_META_IIM_RECORD) continue;
		if (!iw_meta_contains(numbers, count, dataset)) numbers[count++] = dataset;
	}
	return count;
}

/* The legacy's IPTC list joins a record's values: the first, then each repeat after "; ", whatever the repeat holds. False when
   the record is absent. The text is copied into arena. */
static bool iw_meta_iim_list_text(iw_view_u8 iim, uint8_t number, iw_arena* arena, iw_view_u8* value, bool* failed)
{
	iw_reader r;
	uint8_t record, dataset;
	iw_view_u8 part;
	size_t total = 0, used = 0, seen = 0;
	uint8_t* joined;

	*value = iw_view_u8_make(NULL, 0);
	r = iw_reader_make(iim);
	while (iw_meta_iim_next(&r, &record, &dataset, &part))
	{
		if (record != IW_META_IIM_RECORD || dataset != number) continue;
		total += (size_t)(seen != 0 ? 2 : 0) + part.len;
		++seen;
	}
	if (seen == 0) return false;
	joined = iw_arena_alloc_uninit(arena, total != 0 ? total : 1, 1);
	if (joined == NULL)
	{
		*failed = true;
		return false;
	}
	r = iw_reader_make(iim);
	seen = 0;
	while (iw_meta_iim_next(&r, &record, &dataset, &part))
	{
		if (record != IW_META_IIM_RECORD || dataset != number) continue;
		if (seen++ != 0)
		{
			joined[used++] = ';';
			joined[used++] = ' ';
		}
		if (part.len != 0) memcpy(joined + used, part.p, part.len);
		used += part.len;
	}
	*value = iw_view_u8_make(joined, used);
	return true;
}

/* The name a record's row shows: the table's name, else "IPTC:2:<number>". The text is copied into arena. */
static bool iw_meta_iptc_name(iw_arena* arena, uint8_t number, iw_wstring* out)
{
	size_t i;
	wchar_t* text;

	for (i = 0; i < IW_META_COUNT_OF(iw_meta_iptc_names); ++i)
	{
		if (iw_meta_iptc_names[i].number == number)
		{
			*out = iw_meta_wide(iw_meta_iptc_names[i].name);
			return true;
		}
	}
	text = iw_arena_alloc(arena, 32 * sizeof(wchar_t), sizeof(wchar_t));
	if (text == NULL) return false;
	(void)swprintf(text, 32, L"IPTC:2:%u", (unsigned)number);
	*out = iw_wstring_make(text, wcslen(text));
	return true;
}

static void iw_meta_push(iw_meta_list* out, iw_wstring section, iw_wstring key, iw_wstring title,
                         iw_wstring description, iw_wstring value)
{
	iw_meta_row* row = &out->rows[out->count];

	row->section = section;
	row->key = key;
	row->title = title;
	row->description = description;
	row->value = value;
	++out->count;
}

/* The IPTC list: each section's records in its order, then the records no section names, in order of first appearance under
   "Other". A record with no value shows nothing. */
static iw_status iw_meta_list_iptc(iw_view_u8 iim, const uint8_t* numbers, size_t count, iw_arena* arena,
                                   iw_meta_list* out, iw_error* error)
{
	bool shown[256];
	size_t g, r, k;

	memset(shown, 0, sizeof shown);
	for (g = 0; g < IW_META_COUNT_OF(iw_meta_groups); ++g)
	{
		const iw_meta_group* group = &iw_meta_groups[g];

		for (r = 0; r < group->count; ++r)
		{
			const uint8_t record = (uint8_t)group->records[r];
			iw_view_u8 value = iw_view_u8_make(NULL, 0);
			iw_wstring title, text;
			bool failed = false;

			if (!iw_meta_contains(numbers, count, record)) continue;
			(void)iw_meta_iim_list_text(iim, record, arena, &value, &failed);
			if (failed) return iw_meta_fail(error);
			if (value.len == 0) continue;
			if (!iw_meta_iptc_name(arena, record, &title) || !iw_meta_store(arena, value, &text))
				return iw_meta_fail(error);
			iw_meta_push(out, iw_meta_wide(group->title), iw_wstring_make(NULL, 0), title, iw_wstring_make(NULL, 0),
			             text);
			shown[record] = true;
		}
	}
	for (k = 0; k < count; ++k)
	{
		const uint8_t record = numbers[k];
		iw_view_u8 value = iw_view_u8_make(NULL, 0);
		iw_wstring title, text;
		bool failed = false;

		if (shown[record]) continue;
		(void)iw_meta_iim_list_text(iim, record, arena, &value, &failed);
		if (failed) return iw_meta_fail(error);
		if (value.len == 0) continue;
		if (!iw_meta_iptc_name(arena, record, &title) || !iw_meta_store(arena, value, &text))
			return iw_meta_fail(error);
		iw_meta_push(out, iw_meta_wide(L"Other"), iw_wstring_make(NULL, 0), title, iw_wstring_make(NULL, 0), text);
	}
	return IW_OK;
}

/* A text being built in a buffer the caller sized. Bytes past its capacity are refused, and noted in overflow. */
typedef struct iw_meta_text
{
	uint8_t* p;
	size_t cap;
	size_t len;
	bool overflow;
} iw_meta_text;

static void iw_meta_text_put(iw_meta_text* t, iw_view_u8 v)
{
	if (v.len > t->cap - t->len)
	{
		t->overflow = true;
		return;
	}
	if (v.len != 0) memcpy(t->p + t->len, v.p, v.len);
	t->len += v.len;
}

static void iw_meta_text_put_str(iw_meta_text* t, const char* text)
{
	iw_meta_text_put(t, iw_view_u8_make((const uint8_t*)text, strlen(text)));
}

static bool iw_meta_bytes_equal(iw_view_u8 a, iw_view_u8 b)
{
	return a.len == b.len && (a.len == 0 || memcmp(a.p, b.p, a.len) == 0);
}

/* Whether text holds byte c. */
static bool iw_meta_has_byte(iw_view_u8 text, uint8_t c)
{
	size_t i;

	for (i = 0; i < text.len; ++i)
	{
		if (text.p[i] == c) return true;
	}
	return false;
}

/* Whether text holds the pair a then b at or after from. */
static bool iw_meta_has_pair(iw_view_u8 text, size_t from, char a, char b)
{
	size_t i;

	for (i = from; i + 1 < text.len; ++i)
	{
		if (text.p[i] == (uint8_t)a && text.p[i + 1] == (uint8_t)b) return true;
	}
	return false;
}

/* The XMP list's tree: the listing's nodes in document order, read through the listing's block. */
typedef struct iw_meta_xmp_tree
{
	lf_xmp_meta* meta;
	const lf_xmp_property_listing* listing;
	const lf_xmp_property_info* nodes;
	size_t count;
} iw_meta_xmp_tree;

static iw_view_u8 iw_meta_xmp_text(const iw_meta_xmp_tree* t, dd_ref ref)
{
	const dd_string s = dd_block_string(&t->listing->block, ref);

	return iw_view_u8_make(s.p, s.len);
}

/* Whether node lies under base: the same schema, and a path that runs on from base's by a field ('/') or an item ('['). */
static bool iw_meta_xmp_under(const iw_meta_xmp_tree* t, size_t base, size_t node)
{
	const iw_view_u8 bp = iw_meta_xmp_text(t, t->nodes[base].path);
	const iw_view_u8 np = iw_meta_xmp_text(t, t->nodes[node].path);

	if (!iw_meta_bytes_equal(iw_meta_xmp_text(t, t->nodes[base].schema), iw_meta_xmp_text(t, t->nodes[node].schema)))
		return false;
	if (np.len <= bp.len || memcmp(np.p, bp.p, bp.len) != 0) return false;
	return np.p[bp.len] == '/' || np.p[bp.len] == '[';
}

/* The legacy's Composite: the simple, non-empty values under node at, each trimmed and without its qualifiers, joined with "; "
   where the text so far is not empty. */
static void iw_meta_xmp_composite(const iw_meta_xmp_tree* t, size_t at, iw_meta_text* out)
{
	const size_t base = iw_meta_xmp_text(t, t->nodes[at].path).len;
	size_t i;

	for (i = at + 1; i < t->count && iw_meta_xmp_under(t, at, i); ++i)
	{
		const iw_view_u8 path = iw_meta_xmp_text(t, t->nodes[i].path);
		iw_view_u8 value;

		if (iw_meta_has_pair(path, base, '/', '?')) continue;
		value = iw_meta_trim(iw_meta_xmp_text(t, t->nodes[i].value));
		if (!lf_xmp_is_simple(t->nodes[i].options) || value.len == 0) continue;
		if (out->len != 0) iw_meta_text_put_str(out, "; ");
		iw_meta_text_put(out, value);
	}
}

/* The legacy's Items and Join: the items of the array at, each a simple value trimmed or a composite, joined with "; " between
   every item, and quoted where it holds the separator. */
static void iw_meta_xmp_join(const iw_meta_xmp_tree* t, size_t at, iw_meta_text* out)
{
	const size_t base = iw_meta_xmp_text(t, t->nodes[at].path).len;
	size_t i, index = 0;

	for (i = at + 1; i < t->count && iw_meta_xmp_under(t, at, i); ++i)
	{
		const iw_view_u8 path = iw_meta_xmp_text(t, t->nodes[i].path);
		size_t close = base, start;
		iw_meta_text item;

		if (path.len <= base || path.p[base] != '[') continue;
		while (close < path.len && path.p[close] != ']') ++close;
		if (close >= path.len || close + 1 != path.len) continue;
		if (index != 0) iw_meta_text_put_str(out, "; ");
		++index;
		start = out->len;
		item.p = out->p + start;
		item.cap = out->cap - start;
		item.len = 0;
		item.overflow = false;
		if (lf_xmp_is_simple(t->nodes[i].options))
			iw_meta_text_put(&item, iw_meta_trim(iw_meta_xmp_text(t, t->nodes[i].value)));
		else iw_meta_xmp_composite(t, i, &item);
		out->len = start + item.len;
		out->overflow = out->overflow || item.overflow;
		if (iw_meta_has_pair(iw_view_u8_make(out->p + start, item.len), 0, ';', ' '))
		{
			if (item.len + 2 > out->cap - start)
			{
				out->overflow = true;
				continue;
			}
			memmove(out->p + start + 1, out->p + start, item.len);
			out->p[start] = '"';
			out->p[start + item.len + 1] = '"';
			out->len += 2;
		}
	}
}

/* The part of a property's path after its prefix's colon: the whole path when it has no colon. */
static iw_view_u8 iw_meta_local_name(iw_view_u8 path)
{
	size_t i;

	for (i = 0; i < path.len; ++i)
	{
		if (path.p[i] == ':') return iw_view_u8_make(path.p + i + 1, path.len - i - 1);
	}
	return path;
}

/* The legacy's Shown: the value a top-level property shows. Alt text shows its English value, then its language in parentheses
   when it has one; an array its joined items; a struct its composite; a simple value as it is. An alt text with no English value
   shows nothing. */
static void iw_meta_xmp_shown(const iw_meta_xmp_tree* t, size_t at, iw_meta_text* out)
{
	const lf_xmp_option options = t->nodes[at].options;

	if (lf_xmp_is_alt_text(options))
	{
		const iw_view_u8 schema = iw_meta_xmp_text(t, t->nodes[at].schema);
		const iw_view_u8 name = iw_meta_local_name(iw_meta_xmp_text(t, t->nodes[at].path));
		const dd_string none = dd_string_make(NULL, 0);
		dd_string actual, text;
		lf_xmp_option value_options = 0;

		memset(&actual, 0, sizeof actual);
		memset(&text, 0, sizeof text);
		if (!lf_xmp_get_localized_text(t->meta, dd_string_make(schema.p, schema.len), dd_string_make(name.p, name.len),
		                               none, iw_meta_lf("en"), &actual, &text, &value_options))
			return;
		iw_meta_text_put(out, iw_meta_trim(iw_view_u8_make(text.p, text.len)));
		if (actual.len != 0)
		{
			iw_meta_text_put_str(out, " (");
			iw_meta_text_put(out, iw_view_u8_make(actual.p, actual.len));
			iw_meta_text_put_str(out, ")");
		}
		return;
	}
	if (lf_xmp_is_array(options))
	{
		iw_meta_xmp_join(t, at, out);
		return;
	}
	if (lf_xmp_is_struct(options))
	{
		iw_meta_xmp_composite(t, at, out);
		return;
	}
	iw_meta_text_put(out, iw_meta_trim(iw_meta_xmp_text(t, t->nodes[at].value)));
}

/* The section a schema node begins: its namespace's prefix without the colon, then the namespace in parentheses, as the legacy
   names it. The text is copied into arena. */
static bool iw_meta_xmp_section(const iw_meta_xmp_tree* t, size_t schema_at, iw_arena* arena, iw_wstring* out)
{
	const iw_view_u8 uri = iw_meta_xmp_text(t, t->nodes[schema_at].schema);
	dd_string prefix;
	iw_view_u8 name_prefix = iw_view_u8_make(NULL, 0);
	uint8_t* text;
	size_t used = 0;

	memset(&prefix, 0, sizeof prefix);
	if (lf_xmp_namespace_prefix(t->meta, dd_string_make(uri.p, uri.len), &prefix) && prefix.len != 0)
	{
		name_prefix = iw_view_u8_make(prefix.p, prefix.len);
		if (prefix.p[prefix.len - 1] == ':') name_prefix.len -= 1;
	}
	text = iw_arena_alloc_uninit(arena, name_prefix.len + uri.len + 3, 1);
	if (text == NULL) return false;
	if (name_prefix.len != 0) memcpy(text, name_prefix.p, name_prefix.len);
	used = name_prefix.len;
	text[used++] = ' ';
	text[used++] = '(';
	if (uri.len != 0) memcpy(text + used, uri.p, uri.len);
	used += uri.len;
	text[used++] = ')';
	return iw_meta_store(arena, iw_view_u8_make(text, used), out);
}

/* The XMP list: each top-level property in document order, under the section its schema begins. */
static iw_status iw_meta_list_xmp(lf_xmp_meta* meta, const lf_xmp_property_listing* listing, iw_arena* arena,
                                  iw_meta_list* out, iw_error* error)
{
	const lf_xmp_property_info_list items = lf_xmp_property_listing_items(listing);
	iw_meta_xmp_tree t;
	iw_wstring section = iw_wstring_make(NULL, 0);
	size_t i, j, bound = 0, pending = 0;
	bool has_pending = false;
	uint8_t* scratch;

	t.meta = meta;
	t.listing = listing;
	t.nodes = items.p;
	t.count = items.len;

	/* The largest row's text: its subtree's values, each with room for a separator and quotes, and a little more. */
	for (i = 0; i < t.count; ++i)
	{
		size_t total = 256;

		if (lf_xmp_is_schema(t.nodes[i].options)) continue;
		total += iw_meta_xmp_text(&t, t.nodes[i].value).len + 8;
		for (j = i + 1; j < t.count && iw_meta_xmp_under(&t, i, j); ++j)
			total += iw_meta_xmp_text(&t, t.nodes[j].value).len + 8;
		if (total > bound) bound = total;
	}
	scratch = iw_arena_alloc_uninit(arena, bound != 0 ? bound : 1, 1);
	if (scratch == NULL) return iw_meta_fail(error);
	for (i = 0; i < t.count; ++i)
	{
		const iw_view_u8 path = iw_meta_xmp_text(&t, t.nodes[i].path);
		iw_meta_text text;
		iw_wstring title, value;

		if (lf_xmp_is_schema(t.nodes[i].options))
		{
			pending = i;
			has_pending = true;
			continue;
		}
		if (iw_meta_has_byte(path, '/') || iw_meta_has_byte(path, '[')) continue;
		if (has_pending)
		{
			if (!iw_meta_xmp_section(&t, pending, arena, &section)) return iw_meta_fail(error);
			has_pending = false;
		}
		text.p = scratch;
		text.cap = bound;
		text.len = 0;
		text.overflow = false;
		iw_meta_xmp_shown(&t, i, &text);
		if (text.overflow) return iw_meta_fail(error);
		if (!iw_meta_store(arena, iw_meta_local_name(path), &title) ||
		    !iw_meta_store(arena, iw_view_u8_make(text.p, text.len), &value))
			return iw_meta_fail(error);
		iw_meta_push(out, section, iw_wstring_make(NULL, 0), title, iw_wstring_make(NULL, 0), value);
	}
	return IW_OK;
}

/* The text of an EXIF listing's field, copied into arena. */
static bool iw_meta_exif_text(iw_arena* arena, const lf_exif_listing* listing, dd_ref ref, iw_wstring* out)
{
	const dd_string s = dd_block_string(&listing->block, ref);

	return iw_meta_store(arena, iw_view_u8_make(s.p, s.len), out);
}

/* The section name of an EXIF directory, as the legacy's SectionName gives it. */
static iw_wstring iw_meta_exif_section(uint32_t directory)
{
	switch (directory)
	{
	case LF_EXIF_DIRECTORY_PRIMARY: return iw_meta_wide(L"IFD 0");
	case LF_EXIF_DIRECTORY_THUMBNAIL: return iw_meta_wide(L"IFD 1");
	case LF_EXIF_DIRECTORY_EXIF: return iw_meta_wide(L"IFD");
	case LF_EXIF_DIRECTORY_GPS: return iw_meta_wide(L"IFD GPS");
	case LF_EXIF_DIRECTORY_INTEROPERABILITY: return iw_meta_wide(L"IFD Interoperability");
	default: return iw_meta_wide(L"");
	}
}

/* The EXIF list: each directory's entries in order, then the maker notes that have a name, under "Maker Notes". */
static iw_status iw_meta_list_exif(const lf_exif_listing* listing, iw_arena* arena, iw_meta_list* out, iw_error* error)
{
	const lf_exif_listing_directory_list dirs = lf_exif_listing_directories(listing);
	const lf_exif_maker_note_value_list notes = lf_exif_listing_maker_notes(listing);
	const iw_wstring empty = iw_wstring_make(NULL, 0);
	size_t d, e, n;

	for (d = 0; d < dirs.len; ++d)
	{
		const iw_wstring section = iw_meta_exif_section(dirs.p[d].directory);
		const lf_exif_listing_entry_list entries = lf_exif_directory_entries(listing, &dirs.p[d]);

		for (e = 0; e < entries.len; ++e)
		{
			const lf_exif_listing_entry* entry = &entries.p[e];
			iw_wstring name = empty, title = empty, description = empty, value = empty;

			if (entry->has_name && !iw_meta_exif_text(arena, listing, entry->name, &name)) return iw_meta_fail(error);
			if (entry->has_title && !iw_meta_exif_text(arena, listing, entry->title, &title))
				return iw_meta_fail(error);
			if (entry->has_description && !iw_meta_exif_text(arena, listing, entry->description, &description))
				return iw_meta_fail(error);
			if (dd_block_bytes(&listing->block, entry->bytes).len != 0 &&
			    !iw_meta_exif_text(arena, listing, entry->value, &value))
				return iw_meta_fail(error);
			iw_meta_push(out, section, name, title, description, value);
		}
	}
	if (notes.len == 0) return IW_OK;
	for (n = 0; n < notes.len; ++n)
	{
		const lf_exif_maker_note_value* note = &notes.p[n];
		iw_wstring name = empty, title = empty, description = empty, value = empty;

		if (!note->has_name) continue;
		if (!iw_meta_exif_text(arena, listing, note->name, &name)) return iw_meta_fail(error);
		if (name.len == 0) continue;
		if (note->has_title && !iw_meta_exif_text(arena, listing, note->title, &title)) return iw_meta_fail(error);
		if (note->has_description && !iw_meta_exif_text(arena, listing, note->description, &description))
			return iw_meta_fail(error);
		if (!iw_meta_exif_text(arena, listing, note->value, &value)) return iw_meta_fail(error);
		iw_meta_push(out, iw_meta_wide(L"Maker Notes"), name, title, description, value);
	}
	return IW_OK;
}

static iw_status iw_meta_read_iptc_list(const iw_image* image, iw_arena* arena, iw_meta_list* out, iw_error* error)
{
	const iw_view_u8 iim = iw_meta_iim_source(image);
	uint8_t numbers[256];
	size_t count;

	if (iim.len == 0) return IW_OK;
	count = iw_meta_iim_numbers(iim, numbers);
	if (count == 0) return IW_OK;
	out->rows = iw_arena_alloc(arena, count * sizeof(iw_meta_row), sizeof(void*));
	if (out->rows == NULL) return iw_meta_fail(error);
	return iw_meta_list_iptc(iim, numbers, count, arena, out, error);
}

static iw_status iw_meta_read_xmp_list(const iw_image* image, iw_arena* arena, iw_meta_list* out, iw_error* error)
{
	lf_xmp_meta* meta = iw_meta_parse_xmp(image->metadata[IW_META_XMP]);
	const lf_xmp_property_listing* listing = NULL;
	dd_arena scratch;
	dd_pack pack;
	dd_error lf_err;
	iw_status status = IW_OK;

	if (meta == NULL) return IW_OK;
	dd_arena_init_growable(&scratch, iw_dd_allocator(), 16 * 1024);
	memset(&pack, 0, sizeof pack);
	pack.alloc = iw_dd_allocator();
	memset(&lf_err, 0, sizeof lf_err);
	if (lf_xmp_list_properties(meta, &scratch, &pack, &listing, &lf_err) == DD_OK && listing != NULL)
	{
		const size_t count = lf_xmp_property_listing_items(listing).len;

		if (count != 0)
		{
			out->rows = iw_arena_alloc(arena, count * sizeof(iw_meta_row), sizeof(void*));
			status = out->rows == NULL ? iw_meta_fail(error) : iw_meta_list_xmp(meta, listing, arena, out, error);
		}
		if (pack.allocated) dd_block_free(&listing->block, pack.alloc);
	}
	dd_arena_free(&scratch);
	lf_xmp_meta_destroy(meta, iw_dd_allocator());
	return status;
}

static iw_status iw_meta_read_exif_list(const iw_image* image, iw_arena* arena, iw_meta_list* out, iw_error* error)
{
	const iw_view_u8 block = image->metadata[IW_META_EXIF];
	dd_view_u8 view;
	const lf_exif_listing* listing = NULL;
	dd_arena scratch;
	dd_pack pack;
	dd_error lf_err;
	iw_status status = IW_OK;
	size_t count = 0, d;

	if (block.len == 0) return IW_OK;
	view = dd_view_u8_make(block.p, block.len);
	dd_arena_init_growable(&scratch, iw_dd_allocator(), 16 * 1024);
	memset(&pack, 0, sizeof pack);
	pack.alloc = iw_dd_allocator();
	memset(&lf_err, 0, sizeof lf_err);
	if (lf_list_exif(view, NULL, &scratch, &pack, &listing, &lf_err) != DD_OK || listing == NULL)
	{
		dd_arena_free(&scratch);
		return IW_OK;
	}
	{
		const lf_exif_listing_directory_list dirs = lf_exif_listing_directories(listing);

		for (d = 0; d < dirs.len; ++d) count += lf_exif_directory_entries(listing, &dirs.p[d]).len;
		count += lf_exif_listing_maker_notes(listing).len;
	}
	if (count != 0)
	{
		out->rows = iw_arena_alloc(arena, count * sizeof(iw_meta_row), sizeof(void*));
		status = out->rows == NULL ? iw_meta_fail(error) : iw_meta_list_exif(listing, arena, out, error);
	}
	if (pack.allocated) dd_block_free(&listing->block, pack.alloc);
	dd_arena_free(&scratch);
	return status;
}

iw_status iw_meta_read_list(const iw_image* image, iw_meta_list_kind kind, iw_arena* arena, iw_meta_list* out,
                            iw_error* error)
{
	memset(out, 0, sizeof *out);
	switch (kind)
	{
	case IW_META_LIST_IPTC: return iw_meta_read_iptc_list(image, arena, out, error);
	case IW_META_LIST_XMP: return iw_meta_read_xmp_list(image, arena, out, error);
	case IW_META_LIST_EXIF: return iw_meta_read_exif_list(image, arena, out, error);
	}
	return iw_meta_fail(error);
}

/* The Details values: the legacy's ImageMetaData getters for the fields the header names, each read as a General value is. */
iw_status iw_meta_read_details(const iw_image* image, iw_arena* arena, iw_meta_details* out, iw_error* error)
{
	lf_xmp_meta* xmp = iw_meta_parse_xmp(image->metadata[IW_META_XMP]);
	const iw_view_u8 iim = iw_meta_iim_source(image);
	iw_status status;

	memset(out, 0, sizeof *out);
	status = iw_meta_field(xmp, iim, IW_META_SCHEMA_PHOTOSHOP, "CaptionWriter", IW_META_FROM_READ, 122, arena,
	                       &out->caption_writer, error);
	if (status == IW_OK)
		status = iw_meta_field(xmp, iim, IW_META_SCHEMA_PHOTOSHOP, "Instructions", IW_META_FROM_READ, 40, arena,
		                       &out->special_instructions, error);
	if (status == IW_OK)
		status = iw_meta_field(xmp, iim, IW_META_SCHEMA_DC, "creator", IW_META_FROM_ARRAY, 80, arena, &out->byline,
		                       error);
	if (status == IW_OK)
		status = iw_meta_field(xmp, iim, IW_META_SCHEMA_PHOTOSHOP, "AuthorsPosition", IW_META_FROM_READ, 85, arena,
		                       &out->byline_title, error);
	if (status == IW_OK)
		status = iw_meta_field(xmp, iim, IW_META_SCHEMA_PHOTOSHOP, "Credit", IW_META_FROM_READ, 110, arena, &out->credit,
		                       error);
	if (status == IW_OK)
		status = iw_meta_field(xmp, iim, IW_META_SCHEMA_PHOTOSHOP, "Source", IW_META_FROM_READ, 115, arena, &out->source,
		                       error);
	if (status == IW_OK)
		status = iw_meta_field(xmp, iim, IW_META_SCHEMA_DC, "rights", IW_META_FROM_ALT, 116, arena, &out->copyright,
		                       error);
	if (status == IW_OK)
		status = iw_meta_field(xmp, iim, IW_META_SCHEMA_PHOTOSHOP, "Category", IW_META_FROM_READ, 15, arena, &out->category,
		                       error);
	if (status == IW_OK)
		status = iw_meta_field(xmp, iim, IW_META_SCHEMA_PHOTOSHOP, "SupplementalCategory", IW_META_FROM_ARRAY, 20, arena,
		                       &out->sub_category, error);
	if (status == IW_OK)
		status = iw_meta_field(xmp, iim, IW_META_SCHEMA_DC, "title", IW_META_FROM_ALT, 5, arena, &out->object_name,
		                       error);
	if (status == IW_OK)
		status = iw_meta_field(xmp, iim, IW_META_SCHEMA_PHOTOSHOP, "DateCreated", IW_META_FROM_READ, 55, arena,
		                       &out->date_created, error);
	if (status == IW_OK)
		status = iw_meta_field(xmp, iim, IW_META_SCHEMA_PHOTOSHOP, "City", IW_META_FROM_READ, 90, arena, &out->city, error);
	if (status == IW_OK)
		status = iw_meta_field(xmp, iim, IW_META_SCHEMA_PHOTOSHOP, "State", IW_META_FROM_READ, 95, arena,
		                       &out->province_or_state, error);
	if (status == IW_OK)
		status = iw_meta_field(xmp, iim, IW_META_SCHEMA_PHOTOSHOP, "Country", IW_META_FROM_READ, 101, arena,
		                       &out->country_name, error);
	if (status == IW_OK)
		status = iw_meta_field(xmp, iim, IW_META_SCHEMA_PHOTOSHOP, "TransmissionReference", IW_META_FROM_READ, 103, arena,
		                       &out->transmission_reference, error);
	if (xmp != NULL) lf_xmp_meta_destroy(xmp, iw_dd_allocator());
	return status;
}

/* The TIFF stream after an EXIF block's "Exif\0\0", as the legacy's TiffOf reads it: empty when the block has no such signature. */
static dd_view_u8 iw_meta_tiff_of(iw_view_u8 block)
{
	static const uint8_t signature[6] = {'E', 'x', 'i', 'f', 0, 0};
	dd_view_u8 tiff;

	tiff.p = NULL;
	tiff.len = 0;
	if (block.len < 14 || memcmp(block.p, signature, sizeof signature) != 0) return tiff;
	tiff.p = block.p + sizeof signature;
	tiff.len = block.len - sizeof signature;
	return tiff;
}

/* The legacy's Rational: a fraction, both parts zero when absent. */
typedef struct iw_meta_rational
{
	uint32_t numerator;
	uint32_t denominator;
} iw_meta_rational;

/* The legacy's Rational::ToFloat. */
static float iw_meta_rational_float(iw_meta_rational value)
{
	return (float)value.numerator / (float)value.denominator;
}

/* The legacy's ToRational: value times denominator as the numerator. False, and out unchanged, when that does not fit 32 bits. */
static bool iw_meta_to_rational(double value, uint32_t denominator, iw_meta_rational* out)
{
	const double numerator = value * (double)denominator;

	if (!(numerator >= 0.0 && numerator <= 4294967295.0)) return false;
	out->numerator = (uint32_t)llround(numerator);
	out->denominator = denominator;
	return true;
}

/* The legacy's FileTime::SetLocalClock: the date as this machine's clock showed it, converted to UTC. False, and out
   unchanged, when the fields do not make a date. */
static bool iw_meta_set_local_clock(const lf_date* date, FILETIME* out)
{
	SYSTEMTIME st;
	FILETIME local;

	memset(&st, 0, sizeof st);
	st.wYear = (WORD)date->year;
	st.wMonth = (WORD)date->month;
	st.wDay = (WORD)date->day;
	st.wHour = (WORD)date->hour;
	st.wMinute = (WORD)date->minute;
	st.wSecond = (WORD)date->second;
	if (!SystemTimeToFileTime(&st, &local)) return false;
	return LocalFileTimeToFileTime(&local, out) != 0;
}

/* The camera values of an EXIF block, read as the legacy's Exif::Parse reads them. libfiles' blocks are freed here, where read. */
static iw_status iw_meta_camera_exif(iw_view_u8 block, iw_meta_camera* out, iw_error* error)
{
	const dd_view_u8 tiff = iw_meta_tiff_of(block);
	const lf_exif_metadata* exif = NULL;
	const lf_properties_result* props = NULL;
	dd_arena scratch;
	dd_pack exif_pack;
	dd_pack props_pack;
	iw_meta_rational aperture = {0, 0}, exposure = {0, 0}, focal = {0, 0};
	FILETIME taken;
	iw_status status = IW_OK;

	memset(&taken, 0, sizeof taken);
	if (tiff.len == 0) return IW_OK;
	dd_arena_init_growable(&scratch, iw_dd_allocator(), 8 * 1024);
	memset(&exif_pack, 0, sizeof exif_pack);
	exif_pack.alloc = iw_dd_allocator();
	memset(&props_pack, 0, sizeof props_pack);
	props_pack.alloc = iw_dd_allocator();
	if (lf_read_exif(tiff, &scratch, &exif_pack, &exif, NULL) != DD_OK)
	{
		dd_arena_free(&scratch);
		return iw_meta_fail(error);
	}
	if (exif == NULL)
	{
		dd_arena_free(&scratch);
		return IW_OK;
	}

	if (exif->data.f_number >= 1.0f)
		(void)iw_meta_to_rational(2.0 * (double)log2f(exif->data.f_number), 10000, &aperture);
	if (exif->data.exposure_time > 0.0f && exif->data.exposure_time < 1.0f)
	{
		iw_meta_rational time = {0, 0};

		if (iw_meta_to_rational(1.0 / (double)exif->data.exposure_time, 1, &time))
		{
			exposure.numerator = 1;
			exposure.denominator = time.numerator;
		}
	}
	else if (exif->data.exposure_time >= 1.0f)
	{
		(void)iw_meta_to_rational((double)exif->data.exposure_time, 1000, &exposure);
	}
	if (exif->data.focal_length > 0.0f) (void)iw_meta_to_rational((double)exif->data.focal_length, 1000, &focal);

	if (lf_properties_from_exif(exif, &scratch, &props_pack, &props, NULL) != DD_OK)
		status = iw_meta_fail(error);
	else if (lf_date_valid(&props->values.created) && props->values.created.has_time)
		(void)iw_meta_set_local_clock(&props->values.created, &taken);

	if (status == IW_OK)
	{
		out->has_f_number = aperture.denominator != 0;
		if (out->has_f_number)
		{
			const float half = iw_meta_rational_float(aperture) / 2.0f;

			out->f_number = pow(2.0, (double)half);
		}
		out->has_iso_speed = exif->data.iso_speed != 0;
		out->iso_speed = exif->data.iso_speed;
		out->has_exposure_time = exposure.denominator != 0 && iw_meta_rational_float(exposure) > 0.0f;
		if (out->has_exposure_time) out->exposure_time = (double)iw_meta_rational_float(exposure);
		out->has_focal_length = focal.denominator != 0;
		if (out->has_focal_length) out->focal_length = iw_meta_rational_float(focal);
		out->focal_length_35mm = exif->data.focal_length_35mm;
		out->has_date_taken = (taken.dwLowDateTime | taken.dwHighDateTime) != 0;
		out->date_taken = taken;
	}
	if (props != NULL && props_pack.allocated) dd_block_free(&props->block, props_pack.alloc);
	if (exif_pack.allocated) dd_block_free(&exif->block, exif_pack.alloc);
	dd_arena_free(&scratch);
	return status;
}

/* The legacy's PixelFormat::ToString for a page's format: the text its OriginalBpp shows. */
static const char* iw_meta_bpp_text(iw_pixel_format format)
{
	switch (format)
	{
	case IW_PF_PALETTE1: return "1";
	case IW_PF_PALETTE2: return "2";
	case IW_PF_PALETTE4: return "4";
	case IW_PF_PALETTE8:
	case IW_PF_PALETTE8_ALPHA:
	case IW_PF_GRAY8: return "8";
	case IW_PF_555: return "555";
	case IW_PF_565: return "565";
	case IW_PF_24: return "888";
	default: return "8888";
	}
}

/* The camera values of image: the size and depth its loader sets, and the EXIF block's values. */
iw_status iw_meta_read_camera(const iw_image* image, iw_arena* arena, iw_meta_camera* out, iw_error* error)
{
	const char* bpp = "";

	memset(out, 0, sizeof *out);
	out->original_width = image->original_width;
	out->original_height = image->original_height;
	if (image->page_count != 0) bpp = iw_meta_bpp_text(image->original_format);
	if (!iw_meta_store(arena, iw_view_u8_make((const uint8_t*)bpp, strlen(bpp)), &out->original_bpp))
		return iw_meta_fail(error);
	return iw_meta_camera_exif(image->metadata[IW_META_EXIF], out, error);
}

iw_wstring iw_meta_format_camera(const iw_meta_camera* camera, iw_camera_field field, iw_wslice storage)
{
	const iw_wstring empty = {NULL, 0};
	if (storage.len == 0) return empty;
	int n = 0;
	switch (field)
	{
	case IW_CAMERA_APERTURE:
		if (!camera->has_f_number) return empty;
		n = swprintf(storage.p, storage.len, L"f/%.1f", camera->f_number);
		break;
	case IW_CAMERA_ISO:
		if (!camera->has_iso_speed || camera->iso_speed == 0) return empty;
		n = swprintf(storage.p, storage.len, L"%u", camera->iso_speed);
		break;
	case IW_CAMERA_EXPOSURE:
	{
		const float seconds = (float)camera->exposure_time;
		if (!camera->has_exposure_time || seconds <= 0.0f) return empty;
		const float value = seconds < 1.0f ? ceilf(1.0f / seconds) : seconds;
		if (!isfinite(value) || (double)value > INT32_MAX) return empty;
		n = swprintf(storage.p, storage.len, seconds < 1.0f ? L"1/%d s" : L"%d s", (int32_t)value);
		break;
	}
	case IW_CAMERA_FOCAL_LENGTH:
	{
		if (camera->has_focal_length)
			n = swprintf(storage.p, storage.len, L"%.1f mm", (double)camera->focal_length);
		if (n < 0 || (size_t)n >= storage.len) return empty;
		if (camera->focal_length_35mm != 0)
		{
			const int suffix = swprintf(storage.p + n, storage.len - (size_t)n, L" (%umm film eq)",
			                             camera->focal_length_35mm);
			if (suffix < 0 || (size_t)suffix >= storage.len - (size_t)n) return empty;
			return iw_wstring_make(storage.p, (size_t)n + (size_t)suffix);
		}
		break;
	}
	}
	return n > 0 && (size_t)n < storage.len ? iw_wstring_make(storage.p, (size_t)n) : empty;
}

iw_status iw_meta_read_general(const iw_image* image, iw_arena* arena, iw_meta_general* out, iw_error* error)
{
	lf_xmp_meta* xmp = iw_meta_parse_xmp(image->metadata[IW_META_XMP]);
	const iw_view_u8 iim = iw_meta_iim_source(image);
	iw_status status;

	memset(out, 0, sizeof *out);
	status = iw_meta_field(xmp, iim, IW_META_SCHEMA_PHOTOSHOP, "Headline", IW_META_FROM_READ, 105, arena, &out->title,
	                       error);
	if (status == IW_OK)
		status = iw_meta_field(xmp, iim, IW_META_SCHEMA_DC, "subject", IW_META_FROM_ARRAY, 25, arena, &out->tags,
		                       error);
	if (status == IW_OK)
		status = iw_meta_field(xmp, iim, IW_META_SCHEMA_DC, "description", IW_META_FROM_ALT, 120, arena,
		                       &out->description, error);
	if (status == IW_OK)
		status = iw_meta_field(xmp, iim, IW_META_SCHEMA_DC, "creator", IW_META_FROM_ARRAY, 80, arena, &out->byline,
		                       error);
	if (status == IW_OK)
		status = iw_meta_field(xmp, iim, IW_META_SCHEMA_DC, "rights", IW_META_FROM_ALT, 116, arena, &out->copyright,
		                       error);
	if (status == IW_OK)
		status = iw_meta_field(xmp, iim, IW_META_SCHEMA_PHOTOSHOP, "SupplementalCategory", IW_META_FROM_ARRAY, 20,
		                       arena, &out->sub_category, error);
	if (status == IW_OK)
		status = iw_meta_field(xmp, iim, IW_META_SCHEMA_DC, "title", IW_META_FROM_ALT, 5, arena, &out->object_name,
		                       error);
	if (xmp != NULL) lf_xmp_meta_destroy(xmp, iw_dd_allocator());
	return status;
}
