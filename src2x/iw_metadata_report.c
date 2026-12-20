#include "iw_app.h"
#include "iw_codec.h"
#include "iw_dlg.h"
#include "iw_meta.h"
#include "iw_render_surface.h"
#include "iw_ui.h"

enum
{
	IW_METADATA_TEXT_CHARS = 256 * 1024,
	IW_METADATA_PAIRS = 2048
};

typedef struct iw_metadata_builder
{
	iw_arena* arena;
	iw_metadata_table* table;
	size_t remaining;
	bool truncated;
} iw_metadata_builder;

static iw_wstring iw_metadata_copy(iw_arena* arena, iw_wstring text)
{
	if (text.len == 0) return (iw_wstring){0};
	wchar_t* out = iw_arena_alloc_uninit(arena, (text.len + 1) * sizeof *out, _Alignof(wchar_t));
	if (out == NULL) return (iw_wstring){0};
	size_t n = 0;
	for (size_t i = 0; i < text.len; ++i)
	{
		const wchar_t ch = text.p[i];
		if (ch == L'\r' && i + 1 < text.len && text.p[i + 1] == L'\n') continue;
		if (ch == L'\r') out[n++] = L'\n';
		else if (ch >= L' ' || ch == L'\t' || ch == L'\n') out[n++] = ch;
	}
	out[n] = L'\0';
	return iw_wstring_make(out, n);
}

static void iw_metadata_value(iw_metadata_builder* report, iw_wstring key, iw_wstring value)
{
	if (value.len == 0 || report->truncated) return;
	iw_metadata_table* table = report->table;
	if (table->count >= IW_METADATA_PAIRS - 1 || key.len >= report->remaining ||
	    value.len >= report->remaining - key.len)
	{
		report->truncated = true;
		return;
	}
	const iw_metadata_pair pair = {.key = iw_metadata_copy(report->arena, key),
	                               .value = iw_metadata_copy(report->arena, value)};
	report->truncated = report->arena->failed;
	if (!report->truncated && pair.value.len != 0) table->pairs[table->count++] = pair;
	report->remaining -= key.len + value.len + 1;
}

static void iw_metadata_heading(iw_metadata_builder* report, iw_wstring heading)
{
	iw_metadata_value(report, (iw_wstring){0}, heading);
}

static void iw_metadata_count(iw_metadata_builder* text, iw_wstring label, uint64_t count, iw_wstring suffix)
{
	wchar_t storage[48];
	iw_wbuf value = iw_wbuf_make((iw_wslice){storage, ARRAYSIZE(storage)});
	iw_wbuf_add_u64(&value, count);
	iw_wbuf_add(&value, suffix);
	iw_metadata_value(text, label, iw_wbuf_text(&value));
}

static void iw_metadata_summary(iw_metadata_builder* text, const iw_image* image, iw_arena* scratch)
{
	iw_metadata_heading(text, IW_WSTR("Image"));
	iw_metadata_value(text, IW_WSTR("Format"), iw_utf8_to_wide(scratch, image->loader_key));
	const int32_t width = image->original_width > 0 ? image->original_width : image->width;
	const int32_t height = image->original_height > 0 ? image->original_height : image->height;
	if (width > 0 && height > 0)
	{
		wchar_t storage[48];
		iw_wbuf size = iw_wbuf_make((iw_wslice){storage, ARRAYSIZE(storage)});
		iw_wbuf_add_u64(&size, (uint32_t)width);
		iw_wbuf_add(&size, IW_WSTR(" x "));
		iw_wbuf_add_u64(&size, (uint32_t)height);
		iw_wbuf_add(&size, IW_WSTR(" pixels"));
		iw_metadata_value(text, IW_WSTR("Dimensions"), iw_wbuf_text(&size));
	}
	iw_metadata_count(text, IW_WSTR("Color depth"), iw_pixel_bits(image->original_format), IW_WSTR(" bits per pixel"));
	iw_metadata_count(text, IW_WSTR("Frames / pages"), image->page_count, (iw_wstring){0});
	if (image->metadata[IW_META_ICC].len != 0)
		iw_metadata_count(text, IW_WSTR("ICC profile"), image->metadata[IW_META_ICC].len, IW_WSTR(" bytes"));

	iw_meta_general general;
	if (iw_meta_read_general(image, scratch, &general, NULL) != IW_OK)
	{
		iw_metadata_value(text, IW_WSTR("Descriptive metadata"), IW_WSTR("Could not read this section."));
		return;
	}
	if (general.title.len || general.object_name.len || general.description.len || general.tags.len ||
	    general.byline.len || general.copyright.len)
	{
		iw_metadata_heading(text, IW_WSTR("Descriptive metadata"));
		iw_metadata_value(text, IW_WSTR("Title"), general.title);
		iw_metadata_value(text, IW_WSTR("Object name"), general.object_name);
		iw_metadata_value(text, IW_WSTR("Description"), general.description);
		iw_metadata_value(text, IW_WSTR("Tags"), general.tags);
		iw_metadata_value(text, IW_WSTR("Author"), general.byline);
		iw_metadata_value(text, IW_WSTR("Copyright"), general.copyright);
	}
}

static bool iw_metadata_section(iw_metadata_builder* text, const iw_image* image, iw_meta_list_kind kind,
                                iw_wstring heading)
{
	iw_arena scratch;
	iw_arena_init_growable(&scratch, 0);
	iw_meta_list list;
	const iw_status status = iw_meta_read_list(image, kind, &scratch, &list, NULL);
	const bool present = status != IW_OK || list.count != 0;
	if (present)
	{
		iw_metadata_heading(text, heading);
		if (status != IW_OK) iw_metadata_value(text, IW_WSTR("Status"), IW_WSTR("Could not read this section."));
		iw_wstring section = {0};
		for (size_t i = 0; status == IW_OK && i < list.count && !text->truncated; ++i)
		{
			const iw_meta_row* row = &list.rows[i];
			if (!iw_wstring_eq(section, row->section) && !iw_wstring_eq(heading, row->section))
				iw_metadata_heading(text, row->section);
			section = row->section;
			iw_metadata_value(text, row->title.len != 0 ? row->title : row->key, row->value);
		}
	}
	iw_arena_free(&scratch);
	return present;
}

void iw_metadata_report(iw_arena* arena, iw_metadata_table* table)
{
	*table = (iw_metadata_table){0};
	const int32_t focus = iw_folder_focus(&app.folder);
	iw_item item;
	if (focus < 0 || !iw_folder_item(&app.folder, (size_t)focus, &item) ||
	    (item.file_attributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
		return;

	table->pairs = iw_arena_array(arena, IW_METADATA_PAIRS, sizeof *table->pairs, _Alignof(iw_metadata_pair));
	if (table->pairs == NULL)
	{
		table->fallback.value = IW_WSTR("Not enough memory to display metadata.");
		table->pairs = &table->fallback;
		table->count = 1;
		return;
	}
	iw_arena scratch;
	iw_arena_init_growable(&scratch, 0);

	iw_metadata_builder text = {arena, table, IW_METADATA_TEXT_CHARS, false};
	iw_metadata_heading(&text, IW_WSTR("File"));
	iw_metadata_value(&text, IW_WSTR("Name"), item.name);
	iw_metadata_count(&text, IW_WSTR("Size"), item.size, IW_WSTR(" bytes"));
	if (app.doc.image.page_count == 0 || !iw_wstring_eq_ci(item.path, app.doc.path))
		iw_metadata_value(&text, IW_WSTR("Image metadata"), IW_WSTR("Not loaded for this item."));
	else
	{
		const iw_image* image = &app.doc.image;
		iw_metadata_summary(&text, image, &scratch);
		const bool exif = !text.truncated && iw_metadata_section(&text, image, IW_META_LIST_EXIF, IW_WSTR("EXIF"));
		const bool iptc = !text.truncated && iw_metadata_section(&text, image, IW_META_LIST_IPTC, IW_WSTR("IPTC"));
		const bool xmp = !text.truncated && iw_metadata_section(&text, image, IW_META_LIST_XMP, IW_WSTR("XMP"));
		if (!exif && !iptc && !xmp && image->metadata[IW_META_ICC].len == 0)
			iw_metadata_value(&text, IW_WSTR("Embedded metadata"), IW_WSTR("None found."));
	}
	if (text.truncated)
		table->pairs[table->count++].value = arena->failed ? IW_WSTR("Not enough memory to display all metadata.")
		                                                   : IW_WSTR("Metadata display limit reached.");
	iw_arena_free(&scratch);
}

static void iw_metadata_columns(RECT bounds, bool heading, RECT* key, RECT* value)
{
	const int32_t width = bounds.right - bounds.left;
	const int32_t padding = iw_ui_px(12);
	const int32_t gap = padding < width / 4 ? padding : width / 4;
	*value = bounds;
	*key = bounds;
	if (!heading)
	{
		key->right = bounds.left + width / 3;
		value->left = key->right + gap;
	}
}

int32_t iw_metadata_layout(iw_metadata_table* table, int32_t width)
{
	const int32_t section_gap = iw_ui_px(8);
	const int32_t row_gap = iw_ui_px(3);
	int32_t y = 0;
	for (size_t i = 0; i < table->count; ++i)
	{
		iw_metadata_pair* pair = &table->pairs[i];
		const bool heading = pair->key.len == 0;
		RECT key, value;
		iw_metadata_columns((RECT){0, 0, width, 0}, heading, &key, &value);
		const int32_t key_height = heading ? 0
		                                   : iw_style_measure(IW_FONT_STANDARD, IW_TEXT_NORMAL_RIGHT, pair->key, key)
		                                         .bottom;
		const int32_t value_height =
			iw_style_measure(heading ? IW_FONT_HEADING : IW_FONT_STANDARD, IW_TEXT_NORMAL, pair->value, value).bottom;
		if (heading && i != 0) y += section_gap;
		pair->top = y;
		y += key_height > value_height ? key_height : value_height;
		pair->bottom = y;
		y += row_gap;
	}
	return y;
}

void iw_metadata_draw(const iw_metadata_table* table, const iw_surface* surface, RECT bounds)
{
	const COLORREF text = iw_style_colours()->window_text;
	for (size_t i = 0; i < table->count; ++i)
	{
		const iw_metadata_pair* pair = &table->pairs[i];
		const int32_t top = bounds.top + pair->top;
		const int32_t bottom = bounds.top + pair->bottom;
		if (bottom <= surface->clip.top) continue;
		if (top >= surface->clip.bottom) break;
		const bool heading = pair->key.len == 0;
		RECT key, value;
		iw_metadata_columns((RECT){bounds.left, top, bounds.right, bottom}, heading, &key, &value);
		if (!heading) iw_surface_text(surface, pair->key, key, IW_FONT_STANDARD, IW_TEXT_NORMAL_RIGHT, text);
		iw_surface_text(surface, pair->value, value, heading ? IW_FONT_HEADING : IW_FONT_STANDARD, IW_TEXT_NORMAL,
		                text);
	}
}
