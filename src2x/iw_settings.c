/* ImageWalker 2.0, 2.2 and 2.3 in C: the settings, read at start-up and written at exit.

   This is the legacy Settings.cpp, line for line: the defaults of the AppSettings constructor and of each sub-struct, the
   reads of Load (a key that is absent or empty leaves the default in place; a present value is used even when it is junk),
   and the writes of Save in the same order, which fixes the layout of the file. Keys that belong to one release alone are
   read and written only when the release's data says so: the mood keys with the Mood palette, the description keys with the
   description view. The header (iw_settings.h) has the layout of the file. */

#include "iw_settings.h"

#include "iw_file.h"
#include "iw_release.h"
#include "iw_sys.h"

#include "resource.h"

#include <inttypes.h>
#include <string.h>
#include <wchar.h>

/* The splitter positions live on a 0 to 10000 scale. */
#define IW_SPLITTER_MAX 10000
#define IW_SPLITTER_SIDE_PANE (IW_SPLITTER_MAX / 4)
#define IW_SPLITTER_NORMAL (IW_SPLITTER_MAX / 2)
#define IW_SPLITTER_PANEL ((IW_SPLITTER_MAX * 3) / 4)
#define IW_JPEG_QUALITY_DEFAULT 75
#define IW_PELS_PER_METER 2834
#define IW_IMAGE_DETAIL_MAX 2
#define IW_FAVOURITES_LIMIT 1000000u

/* ---- Reading and writing one value: the legacy's Get and Set overloads ----------------------------------------------- */

static void iw_get_int(iw_wstring path, iw_wstring section, iw_wstring key, int32_t* value)
{
	*value = iw_ini_read_int(path, section, key, *value);
}

static void iw_get_dword(iw_wstring path, iw_wstring section, iw_wstring key, uint32_t* value)
{
	*value = iw_ini_read_dword(path, section, key, *value);
}

static void iw_get_bool(iw_wstring path, iw_wstring section, iw_wstring key, bool* value)
{
	*value = iw_ini_read_bool(path, section, key, *value);
}

/* A text value, copied into the settings' arena. An absent or empty value keeps the current one, as the legacy's CString
   Get did. */
static void iw_get_text(iw_arena* a, iw_wstring path, iw_wstring section, iw_wstring key, iw_wstring* value)
{
	*value = iw_ini_read_string(a, path, section, key, *value);
}

static void iw_set_int(iw_wstring path, iw_wstring section, iw_wstring key, int32_t value)
{
	iw_ini_write_int(path, section, key, value);
}

static void iw_set_dword(iw_wstring path, iw_wstring section, iw_wstring key, uint32_t value)
{
	iw_ini_write_dword(path, section, key, value);
}

static void iw_set_bool(iw_wstring path, iw_wstring section, iw_wstring key, bool value)
{
	iw_ini_write_bool(path, section, key, value);
}

static void iw_set_text(iw_wstring path, iw_wstring section, iw_wstring key, iw_wstring value)
{
	iw_ini_write_string(path, section, key, value);
}

/* A splitter position: a value of zero or below, or the full scale and above, is an older build's default, since a pane
   dragged shut still persists as half (GetProportionalPos never returns zero). */
static void iw_get_splitter(iw_wstring path, iw_wstring section, iw_wstring key, int32_t* value, int32_t fallback)
{
	iw_get_int(path, section, key, value);
	if (*value <= 0 || *value >= IW_SPLITTER_MAX) *value = fallback;
}

/* ---- Lists of numbers and strings ------------------------------------------------------------------------------------- */

/* A default list of numbers, copied into a. */
static iw_dword_list iw_dword_list_of(iw_arena* a, const uint32_t* values, size_t count)
{
	iw_dword_list list = {NULL, 0};
	uint32_t* p = (uint32_t*)iw_arena_array(a, count, sizeof(uint32_t), sizeof(uint32_t));
	if (p == NULL) return list;
	for (size_t i = 0; i < count; ++i) p[i] = values[i];
	list.p = p;
	list.count = count;
	return list;
}

/* The tokens of a CArrayDWORD string: maximal runs of characters that are neither a space nor a dash. The numbers are
   read as _ttol reads them. A string with no token leaves the list as it is; an empty string empties it. Returns false
   when the arena refuses the list. */
static bool iw_dword_list_parse(iw_arena* a, iw_wstring text, iw_dword_list* list)
{
	if (text.len == 0)
	{
		list->p = NULL;
		list->count = 0;
		return true;
	}
	size_t count = 0;
	bool inside = false;
	for (size_t i = 0; i <= text.len; ++i)
	{
		const bool separator = i == text.len || text.p[i] == L' ' || text.p[i] == L'-';
		if (!separator && !inside) ++count;
		inside = !separator;
	}
	if (count == 0) return true;

	uint32_t* p = (uint32_t*)iw_arena_array(a, count, sizeof(uint32_t), sizeof(uint32_t));
	if (p == NULL) return false;
	size_t n = 0;
	size_t start = 0;
	for (size_t i = 0; i <= text.len; ++i)
	{
		const bool separator = i == text.len || text.p[i] == L' ' || text.p[i] == L'-';
		if (separator)
		{
			if (i > start && n < count) p[n++] = (uint32_t)iw_parse_long(iw_wstring_make(text.p + start, i - start));
			start = i + 1;
		}
	}
	list->p = p;
	list->count = n;
	return true;
}

/* The CArrayDWORD string of a list: each number in decimal, then a dash; empty for an empty list. */
static bool iw_dword_list_text(iw_arena* a, const iw_dword_list* list, iw_wstring* text)
{
	size_t chars = 0;
	for (size_t i = 0; i < list->count; ++i)
	{
		if (!iw_add_size(chars, 12, &chars)) return false;
	}
	wchar_t* p = (wchar_t*)iw_arena_alloc_uninit(a, (chars + 1) * sizeof(wchar_t), sizeof(wchar_t));
	if (p == NULL) return false;
	size_t at = 0;
	for (size_t i = 0; i < list->count; ++i)
	{
		const int n = swprintf_s(p + at, chars + 1 - at, L"%" PRIu32 L"-", list->p[i]);
		at += n > 0 ? (size_t)n : 0;
	}
	p[at] = 0;
	*text = iw_wstring_make(p, at);
	return true;
}

/* Reads a CArrayDWORD key: only a value that is present and not empty is parsed, as the legacy did. */
static void iw_get_dword_list(iw_arena* a, iw_wstring path, iw_wstring section, iw_wstring key, iw_dword_list* list)
{
	iw_wstring text = {NULL, 0};
	if (iw_ini_read_text(a, path, section, key, &text) && text.len != 0) iw_dword_list_parse(a, text, list);
}

/* Writes a CArrayDWORD key. The text lives in a temporary arena the caller gives back. */
static void iw_set_dword_list(iw_arena* scratch, iw_wstring path, iw_wstring section, iw_wstring key,
                              const iw_dword_list* list)
{
	const iw_arena_mark mark = iw_arena_save(scratch);
	iw_wstring text = {NULL, 0};
	if (iw_dword_list_text(scratch, list, &text)) iw_set_text(path, section, key, text);
	iw_arena_restore(scratch, mark);
}

/* ---- Resource strings ------------------------------------------------------------------------------------------------- */

/* A string of the release's string table, copied into a. The fallback is used when the table has none. */
static iw_wstring iw_resource_text(iw_arena* a, UINT id, iw_wstring fallback)
{
	wchar_t buffer[512];
	const int n = LoadStringW(GetModuleHandleW(NULL), id, buffer, 512);
	if (n <= 0) return fallback;
	return iw_arena_wstring(a, iw_wstring_make(buffer, (size_t)n));
}

/* ---- Defaults ---------------------------------------------------------------------------------------------------------- */

static void iw_settings_defaults(iw_settings* s)
{
	iw_arena* a = &s->strings;

	s->splitter_pos = IW_SPLITTER_SIDE_PANE;
	s->view_mode = 0;
	s->default_folder = IW_WSTR("");
	memset(&s->placement, 0, sizeof s->placement);

	iw_defaults_settings* d = &s->defaults;
	d->description_page = 0;
	d->columns = 3;
	d->rows = 3;
	d->thumb_cx = 200;
	d->thumb_cy = 200;
	d->use_effects = true;
	d->show_descriptions = true;
	d->zoom_thumbnails = true;
	d->exif_auto_rotate = true;
	d->double_click_shows_full_screen = true;
	d->tool_tips = true;
	d->hidden = false;
	d->markers = true;
	d->short_dates = true;
	d->walk_folders = true;
	{
		static const uint32_t annotations[] = {0};
		static const uint32_t columns[] = {0, 1, 2, 3};
		d->view_annotations = iw_dword_list_of(a, annotations, 1);
		d->view_columns = iw_dword_list_of(a, columns, 4);
	}
	d->resolution = 0;
	d->x_pels_per_meter = IW_PELS_PER_METER;
	d->y_pels_per_meter = IW_PELS_PER_METER;
	d->image_detail_level = 1;
	d->capture = iw_arena_wstring(a, IW_WSTR("JPG"));
	d->mood = 0;
	d->show_description = true;
	d->black_background = true;
	d->black_skin = true;

	s->codec.quality = IW_JPEG_QUALITY_DEFAULT;
	s->codec.progressive = false;
	s->codec.optimize = false;

	s->search.text = IW_WSTR("");
	s->search.only_show_images = false;
	s->search.size = false;
	s->search.date_modified = false;
	s->search.date_taken = false;
	s->search.size_option = 0;
	s->search.size_kb = 100;
	s->search.number_of_days = 30;
	s->search.month = 0;
	s->search.year = 0;

	s->rename.position = 0;
	s->rename.name_template = iw_arena_wstring(a, IW_WSTR("File####"));

	s->tags = IW_WSTR("");

	s->normal_splitter_pos = IW_SPLITTER_NORMAL;
	s->scale = iw_resource_text(a, IDS_FIT, IW_WSTR("Fit"));
	s->folder_view = 0;
	s->thumbnail_size = 0;
	s->description_splitter_pos = IW_SPLITTER_PANEL;

	s->edit_splitter_pos = IW_SPLITTER_PANEL;

	iw_print_settings* p = &s->print;
	p->center = true;
	p->landscape = false;
	p->one_per_page = false;
	p->selected = false;
	p->shadow = true;
	p->frame = true;
	p->show_footer = true;
	p->show_header = true;
	p->show_page_numbers = true;
	p->word_wrap = true;
	p->rotate_best = 0;
	p->columns = 3;
	p->rows = 3;
	p->header = iw_resource_text(a, IDS_PRINT_HEADER, IW_WSTR("Images"));
	p->footer = iw_resource_text(a, IDS_PRINT_FOOTER, IW_WSTR("www.ImageWalker.com"));
	p->background = 0x00FFFFFF;
	p->margin.left = 1000;
	p->margin.top = 1000;
	p->margin.right = 1000;
	p->margin.bottom = 1000;
	{
		static const uint32_t annotations[] = {11, 1, 18};
		p->annotations = iw_dword_list_of(a, annotations, 3);
	}
	s->print_splitter_pos = IW_SPLITTER_PANEL;

	s->favourites.p = NULL;
	s->favourites.count = 0;

	const iw_tool_target target = {false, false, true, IW_WSTR("")};
	s->convert_tool.target = target;
	s->convert_tool.loader = iw_arena_wstring(a, IW_WSTR("JPG"));
	s->convert_tool.codec = s->codec;
	s->convert_tool.codec.quality = IW_JPEG_QUALITY_DEFAULT;
	s->convert_tool.codec.progressive = false;
	s->convert_tool.codec.optimize = false;

	s->resize_tool.target = target;
	s->resize_tool.width = 640;
	s->resize_tool.height = 480;
	s->resize_tool.keep_aspect = true;
	s->resize_tool.scale_down = false;
	s->resize_tool.filter = 0;
	s->resize_tool.type = 0;
	s->resize_tool.x_pels_per_meter = IW_PELS_PER_METER;
	s->resize_tool.y_pels_per_meter = IW_PELS_PER_METER;

	s->jpeg_tool.target = target;
	s->jpeg_tool.mirror_lr = false;
	s->jpeg_tool.mirror_tb = false;
	s->jpeg_tool.rotate_90 = false;
	s->jpeg_tool.rotate_180 = false;
	s->jpeg_tool.rotate_270 = false;
	s->jpeg_tool.grey_scale = false;
	s->jpeg_tool.drop_edge = false;
	s->jpeg_tool.optimize = false;
	s->jpeg_tool.progressive = false;

	s->contact_sheet_tool.target = target;
	s->contact_sheet_tool.position = 0;
	s->contact_sheet_tool.template_text = IW_WSTR("");
	s->contact_sheet_tool.loader = iw_arena_wstring(a, IW_WSTR("JPG"));
	s->contact_sheet_tool.codec = s->convert_tool.codec;
	s->contact_sheet_tool.print = s->print;
}

/* ---- Reading ----------------------------------------------------------------------------------------------------------- */

static void iw_read_codec(iw_wstring path, iw_wstring section, iw_codec_settings* codec)
{
	iw_get_int(path, section, IW_WSTR("Quality"), &codec->quality);
	iw_get_bool(path, section, IW_WSTR("Progressive"), &codec->progressive);
	iw_get_bool(path, section, IW_WSTR("Optimize"), &codec->optimize);
	if (codec->quality < 1) codec->quality = 1;
	if (codec->quality > 100) codec->quality = 100;
}

static void iw_read_print(iw_arena* a, iw_wstring path, iw_wstring section, iw_print_settings* p)
{
	iw_get_bool(path, section, IW_WSTR("Shadow"), &p->shadow);
	iw_get_bool(path, section, IW_WSTR("Frame"), &p->frame);
	iw_get_bool(path, section, IW_WSTR("PrintSelected"), &p->selected);
	iw_get_bool(path, section, IW_WSTR("PrintOnePerPage"), &p->one_per_page);
	iw_get_bool(path, section, IW_WSTR("PrintLandscape"), &p->landscape);
	iw_get_int(path, section, IW_WSTR("PrintRotateBest"), &p->rotate_best);
	iw_get_int(path, section, IW_WSTR("Columns"), &p->columns);
	iw_get_int(path, section, IW_WSTR("Rows"), &p->rows);
	iw_get_bool(path, section, IW_WSTR("ShowFooter"), &p->show_footer);
	iw_get_bool(path, section, IW_WSTR("ShowHeader"), &p->show_header);
	iw_get_bool(path, section, IW_WSTR("ShowPageNumbers"), &p->show_page_numbers);
	iw_get_text(a, path, section, IW_WSTR("Header"), &p->header);
	iw_get_text(a, path, section, IW_WSTR("Footer"), &p->footer);
	iw_get_dword(path, section, IW_WSTR("ColorBackGround"), &p->background);
	iw_get_bool(path, section, IW_WSTR("Center"), &p->center);
	iw_get_bool(path, section, IW_WSTR("WordWrap"), &p->word_wrap);

	/* A margin is read only when its stored blob is exactly the RECT's length. */
	RECT margin;
	if (iw_ini_read_binary(path, section, IW_WSTR("PrintMargin"), (iw_slice_u8){(uint8_t*)&margin, sizeof margin}))
		p->margin = margin;

	iw_get_dword_list(a, path, section, IW_WSTR("Annotations"), &p->annotations);
}

static void iw_read_tool_target(iw_arena* a, iw_wstring path, iw_wstring section, iw_tool_target* t)
{
	iw_get_bool(path, section, IW_WSTR("Recurse"), &t->recurse);
	iw_get_bool(path, section, IW_WSTR("Overwrite"), &t->overwrite);
	iw_get_bool(path, section, IW_WSTR("Folder"), &t->folder);
	iw_get_text(a, path, section, IW_WSTR("FolderOut"), &t->folder_out);
}

static void iw_read_tools(iw_arena* a, iw_wstring path, iw_settings* s)
{
	iw_convert_tool* c = &s->convert_tool;
	iw_wstring section = IW_WSTR("ConvertTool");
	iw_read_tool_target(a, path, section, &c->target);
	iw_get_text(a, path, section, IW_WSTR("Loader"), &c->loader);
	iw_read_codec(path, section, &c->codec);

	iw_resize_tool* r = &s->resize_tool;
	section = IW_WSTR("ResizeTool");
	iw_read_tool_target(a, path, section, &r->target);
	iw_get_int(path, section, IW_WSTR("Width"), &r->width);
	iw_get_int(path, section, IW_WSTR("Height"), &r->height);
	iw_get_bool(path, section, IW_WSTR("KeepAspect"), &r->keep_aspect);
	iw_get_bool(path, section, IW_WSTR("ScaleDown"), &r->scale_down);
	iw_get_int(path, section, IW_WSTR("Filter"), &r->filter);
	iw_get_int(path, section, IW_WSTR("Type"), &r->type);
	iw_get_dword(path, section, IW_WSTR("XPelsPerMeter"), &r->x_pels_per_meter);
	iw_get_dword(path, section, IW_WSTR("YPelsPerMeter"), &r->y_pels_per_meter);

	iw_jpeg_tool* j = &s->jpeg_tool;
	section = IW_WSTR("JpegTool");
	iw_read_tool_target(a, path, section, &j->target);
	iw_get_bool(path, section, IW_WSTR("MirrorLR"), &j->mirror_lr);
	iw_get_bool(path, section, IW_WSTR("MirrorTB"), &j->mirror_tb);
	iw_get_bool(path, section, IW_WSTR("Rotate90"), &j->rotate_90);
	iw_get_bool(path, section, IW_WSTR("Rotate180"), &j->rotate_180);
	iw_get_bool(path, section, IW_WSTR("Rotate270"), &j->rotate_270);
	iw_get_bool(path, section, IW_WSTR("GreyScale"), &j->grey_scale);
	iw_get_bool(path, section, IW_WSTR("DropEdge"), &j->drop_edge);
	iw_get_bool(path, section, IW_WSTR("Optimize"), &j->optimize);
	iw_get_bool(path, section, IW_WSTR("Progressive"), &j->progressive);

	iw_contact_tool* t = &s->contact_sheet_tool;
	section = IW_WSTR("ContactSheetTool");
	iw_read_tool_target(a, path, section, &t->target);
	iw_get_int(path, section, IW_WSTR("Position"), &t->position);
	iw_get_text(a, path, section, IW_WSTR("Template"), &t->template_text);
	iw_get_text(a, path, section, IW_WSTR("Loader"), &t->loader);
	/* OutputFolder is read in preference to FolderOut, as the legacy's ContactSheetToolSettings did. */
	iw_get_text(a, path, section, IW_WSTR("OutputFolder"), &t->target.folder_out);
	iw_read_codec(path, section, &t->codec);
	iw_read_print(a, path, IW_WSTR("ContactSheetTool\\Options"), &t->print);
}

static void iw_settings_read(iw_settings* s, iw_wstring path, const iw_release* rel)
{
	iw_arena* a = &s->strings;
	iw_defaults_settings* d = &s->defaults;
	const iw_wstring defaults = IW_WSTR("Settings\\Defaults");

	iw_get_dword(path, defaults, IW_WSTR("DescriptionPage"), &d->description_page);
	iw_get_int(path, defaults, IW_WSTR("Columns"), &d->columns);
	iw_get_int(path, defaults, IW_WSTR("Rows"), &d->rows);
	iw_get_int(path, defaults, IW_WSTR("ThumbCX"), &d->thumb_cx);
	iw_get_int(path, defaults, IW_WSTR("ThumbCY"), &d->thumb_cy);
	iw_get_bool(path, defaults, IW_WSTR("UseEffects"), &d->use_effects);
	iw_get_bool(path, defaults, IW_WSTR("ShowDescriptions"), &d->show_descriptions);
	iw_get_bool(path, defaults, IW_WSTR("ZoomThumbnails"), &d->zoom_thumbnails);
	iw_get_bool(path, defaults, IW_WSTR("ExifAutoRotate"), &d->exif_auto_rotate);
	iw_get_bool(path, defaults, IW_WSTR("DoubleClickShowsFullScreen"), &d->double_click_shows_full_screen);
	iw_get_bool(path, defaults, IW_WSTR("ToolTips"), &d->tool_tips);
	iw_get_bool(path, defaults, IW_WSTR("Hidden"), &d->hidden);
	iw_get_bool(path, defaults, IW_WSTR("Markers"), &d->markers);
	iw_get_bool(path, defaults, IW_WSTR("ShortDates"), &d->short_dates);
	iw_get_bool(path, defaults, IW_WSTR("WalkFolders"), &d->walk_folders);
	iw_get_dword_list(a, path, defaults, IW_WSTR("ViewAnnotations"), &d->view_annotations);
	iw_get_dword_list(a, path, defaults, IW_WSTR("ViewColumns"), &d->view_columns);
	if (rel->palette == IW_PALETTE_MOOD) iw_get_int(path, defaults, IW_WSTR("Mood"), &d->mood);
	iw_get_int(path, defaults, IW_WSTR("Resolution"), &d->resolution);
	iw_get_dword(path, defaults, IW_WSTR("XPelsPerMeter"), &d->x_pels_per_meter);
	iw_get_dword(path, defaults, IW_WSTR("YPelsPerMeter"), &d->y_pels_per_meter);
	if (rel->info_panel)
		iw_get_bool(path, defaults, IW_WSTR("ShowDescription"), &d->show_description);
	iw_get_int(path, defaults, IW_WSTR("ImageDetailLevel"), &d->image_detail_level);
	if (d->image_detail_level < 0) d->image_detail_level = 0;
	if (d->image_detail_level > IW_IMAGE_DETAIL_MAX) d->image_detail_level = IW_IMAGE_DETAIL_MAX;
	if (rel->palette == IW_PALETTE_MOOD) iw_get_bool(path, defaults, IW_WSTR("BlackBackground"), &d->black_background);
	if (rel->chrome == IW_CHROME_BLACK_SKIN) iw_get_bool(path, defaults, IW_WSTR("BlackSkin"), &d->black_skin);
	iw_get_text(a, path, defaults, IW_WSTR("Capture"), &d->capture);

	iw_read_codec(path, IW_WSTR("Settings\\Codec"), &s->codec);

	iw_search_settings* search = &s->search;
	const iw_wstring search_section = IW_WSTR("Settings\\Search");
	iw_get_text(a, path, search_section, IW_WSTR("Text"), &search->text);
	iw_get_bool(path, search_section, IW_WSTR("OnlyShowImages"), &search->only_show_images);
	iw_get_bool(path, search_section, IW_WSTR("Size"), &search->size);
	iw_get_bool(path, search_section, IW_WSTR("DateModified"), &search->date_modified);
	iw_get_bool(path, search_section, IW_WSTR("DateTaken"), &search->date_taken);
	iw_get_int(path, search_section, IW_WSTR("SizeOption"), &search->size_option);
	iw_get_int(path, search_section, IW_WSTR("SizeKB"), &search->size_kb);
	iw_get_int(path, search_section, IW_WSTR("NumberOfDays"), &search->number_of_days);
	iw_get_int(path, search_section, IW_WSTR("Month"), &search->month);
	iw_get_int(path, search_section, IW_WSTR("Year"), &search->year);

	const iw_wstring rename_section = IW_WSTR("Settings\\Rename");
	iw_get_int(path, rename_section, IW_WSTR("Position"), &s->rename.position);
	iw_get_text(a, path, rename_section, IW_WSTR("Template"), &s->rename.name_template);

	iw_get_text(a, path, IW_WSTR("Settings\\Tags"), IW_WSTR("Tags"), &s->tags);

	const iw_wstring root = IW_WSTR("Settings");
	iw_get_splitter(path, root, IW_WSTR("SplitterPos"), &s->splitter_pos, IW_SPLITTER_SIDE_PANE);
	iw_get_int(path, root, IW_WSTR("ViewMode"), &s->view_mode);
	iw_get_text(a, path, root, IW_WSTR("DefaultFolder"), &s->default_folder);

	/* The window placement is read only when its blob is exactly the structure's length. */
	WINDOWPLACEMENT placement;
	if (iw_ini_read_binary(path, root, IW_WSTR("WindowRect"), (iw_slice_u8){(uint8_t*)&placement, sizeof placement}))
		s->placement = placement;
	else memset(&s->placement, 0, sizeof s->placement);

	const iw_wstring normal = IW_WSTR("Settings\\Normal");
	iw_get_splitter(path, normal, IW_WSTR("SplitterPos"), &s->normal_splitter_pos, IW_SPLITTER_NORMAL);
	iw_get_text(a, path, normal, IW_WSTR("Scale"), &s->scale);
	iw_get_int(path, normal, IW_WSTR("FolderView"), &s->folder_view);
	iw_get_int(path, normal, IW_WSTR("ThumbSize"), &s->thumbnail_size);
	iw_get_splitter(path, normal, IW_WSTR("DescriptionSplitterPos"), &s->description_splitter_pos, IW_SPLITTER_PANEL);

	iw_get_splitter(path, IW_WSTR("Settings\\Edit"), IW_WSTR("SplitterPos"), &s->edit_splitter_pos, IW_SPLITTER_PANEL);

	const iw_wstring print = IW_WSTR("Settings\\PrintOptions");
	iw_get_splitter(path, print, IW_WSTR("SplitterPos"), &s->print_splitter_pos, IW_SPLITTER_PANEL);
	iw_read_print(a, path, print, &s->print);

	/* The favourites: Count, then Item 0, Item 1 ... until an item is missing or empty, as the legacy's loop stops. */
	s->favourites.p = NULL;
	s->favourites.count = 0;
	uint32_t count = 0;
	iw_get_dword(path, IW_WSTR("Settings\\CopyToList"), IW_WSTR("Count"), &count);
	iw_wstring* items = NULL;
	size_t capacity = 0;
	for (uint32_t i = 0; i < count && i < IW_FAVOURITES_LIMIT; ++i)
	{
		wchar_t key[32];
		swprintf_s(key, 32, L"Item %" PRId32, (int32_t)i);
		iw_wstring text = {NULL, 0};
		if (!iw_ini_read_text(a, path, IW_WSTR("Settings\\CopyToList"), iw_wstring_cstr(key), &text) || text.len == 0)
			break;
		if (s->favourites.count == capacity)
		{
			const size_t grown = capacity == 0 ? 8 : capacity * 2;
			iw_wstring* next = (iw_wstring*)iw_arena_array(a, grown, sizeof(iw_wstring), sizeof(iw_wstring));
			if (next == NULL) break;
			if (items != NULL) memcpy(next, items, s->favourites.count * sizeof(iw_wstring));
			items = next;
			capacity = grown;
		}
		items[s->favourites.count++] = text;
	}
	s->favourites.p = items;

	iw_read_tools(a, path, s);
}

/* ---- Writing ----------------------------------------------------------------------------------------------------------- */

static void iw_write_codec(iw_wstring path, iw_wstring section, const iw_codec_settings* codec)
{
	iw_set_int(path, section, IW_WSTR("Quality"), codec->quality);
	iw_set_bool(path, section, IW_WSTR("Progressive"), codec->progressive);
	iw_set_bool(path, section, IW_WSTR("Optimize"), codec->optimize);
}

static void iw_write_print(iw_arena* scratch, iw_wstring path, iw_wstring section, const iw_print_settings* p)
{
	iw_set_bool(path, section, IW_WSTR("Shadow"), p->shadow);
	iw_set_bool(path, section, IW_WSTR("Frame"), p->frame);
	iw_set_bool(path, section, IW_WSTR("PrintSelected"), p->selected);
	iw_set_bool(path, section, IW_WSTR("PrintOnePerPage"), p->one_per_page);
	iw_set_bool(path, section, IW_WSTR("PrintLandscape"), p->landscape);
	iw_set_int(path, section, IW_WSTR("PrintRotateBest"), p->rotate_best);
	iw_ini_write_binary(path, section, IW_WSTR("PrintMargin"),
	                    (iw_view_u8){(const uint8_t*)&p->margin, sizeof p->margin});
	iw_set_int(path, section, IW_WSTR("Columns"), p->columns);
	iw_set_int(path, section, IW_WSTR("Rows"), p->rows);
	iw_set_bool(path, section, IW_WSTR("ShowFooter"), p->show_footer);
	iw_set_bool(path, section, IW_WSTR("ShowHeader"), p->show_header);
	iw_set_bool(path, section, IW_WSTR("ShowPageNumbers"), p->show_page_numbers);
	iw_set_text(path, section, IW_WSTR("Header"), p->header);
	iw_set_text(path, section, IW_WSTR("Footer"), p->footer);
	iw_set_dword(path, section, IW_WSTR("ColorBackGround"), p->background);
	iw_set_dword_list(scratch, path, section, IW_WSTR("Annotations"), &p->annotations);
	iw_set_bool(path, section, IW_WSTR("Center"), p->center);
	iw_set_bool(path, section, IW_WSTR("WordWrap"), p->word_wrap);
}

static void iw_write_tool_target(iw_wstring path, iw_wstring section, const iw_tool_target* t)
{
	iw_set_bool(path, section, IW_WSTR("Recurse"), t->recurse);
	iw_set_bool(path, section, IW_WSTR("Overwrite"), t->overwrite);
	iw_set_bool(path, section, IW_WSTR("Folder"), t->folder);
	iw_set_text(path, section, IW_WSTR("FolderOut"), t->folder_out);
}

static void iw_write_tools(iw_arena* scratch, iw_wstring path, const iw_settings* s)
{
	const iw_convert_tool* c = &s->convert_tool;
	iw_wstring section = IW_WSTR("ConvertTool");
	iw_write_tool_target(path, section, &c->target);
	iw_set_text(path, section, IW_WSTR("Loader"), c->loader);
	iw_write_codec(path, section, &c->codec);

	const iw_resize_tool* r = &s->resize_tool;
	section = IW_WSTR("ResizeTool");
	iw_write_tool_target(path, section, &r->target);
	iw_set_int(path, section, IW_WSTR("Width"), r->width);
	iw_set_int(path, section, IW_WSTR("Height"), r->height);
	iw_set_bool(path, section, IW_WSTR("KeepAspect"), r->keep_aspect);
	iw_set_bool(path, section, IW_WSTR("ScaleDown"), r->scale_down);
	iw_set_int(path, section, IW_WSTR("Filter"), r->filter);
	iw_set_int(path, section, IW_WSTR("Type"), r->type);
	iw_set_dword(path, section, IW_WSTR("XPelsPerMeter"), r->x_pels_per_meter);
	iw_set_dword(path, section, IW_WSTR("YPelsPerMeter"), r->y_pels_per_meter);

	const iw_jpeg_tool* j = &s->jpeg_tool;
	section = IW_WSTR("JpegTool");
	iw_write_tool_target(path, section, &j->target);
	iw_set_bool(path, section, IW_WSTR("MirrorLR"), j->mirror_lr);
	iw_set_bool(path, section, IW_WSTR("MirrorTB"), j->mirror_tb);
	iw_set_bool(path, section, IW_WSTR("Rotate90"), j->rotate_90);
	iw_set_bool(path, section, IW_WSTR("Rotate180"), j->rotate_180);
	iw_set_bool(path, section, IW_WSTR("Rotate270"), j->rotate_270);
	iw_set_bool(path, section, IW_WSTR("GreyScale"), j->grey_scale);
	iw_set_bool(path, section, IW_WSTR("DropEdge"), j->drop_edge);
	iw_set_bool(path, section, IW_WSTR("Optimize"), j->optimize);
	iw_set_bool(path, section, IW_WSTR("Progressive"), j->progressive);

	const iw_contact_tool* t = &s->contact_sheet_tool;
	section = IW_WSTR("ContactSheetTool");
	iw_write_tool_target(path, section, &t->target);
	iw_set_int(path, section, IW_WSTR("Position"), t->position);
	iw_set_text(path, section, IW_WSTR("Template"), t->template_text);
	iw_set_text(path, section, IW_WSTR("Loader"), t->loader);
	iw_set_text(path, section, IW_WSTR("OutputFolder"), t->target.folder_out);
	iw_write_codec(path, section, &t->codec);
	iw_write_print(scratch, path, IW_WSTR("ContactSheetTool\\Options"), &t->print);
}

void iw_settings_save(const iw_settings* s)
{
	const iw_wstring path = s->path;
	if (path.len == 0) return;
	const iw_release* rel = iw_release_get();
	const iw_defaults_settings* d = &s->defaults;
	iw_arena scratch;
	iw_arena_init_growable(&scratch, 0);

	const iw_wstring defaults = IW_WSTR("Settings\\Defaults");
	iw_set_dword(path, defaults, IW_WSTR("DescriptionPage"), d->description_page);
	iw_set_int(path, defaults, IW_WSTR("Columns"), d->columns);
	iw_set_int(path, defaults, IW_WSTR("Rows"), d->rows);
	iw_set_int(path, defaults, IW_WSTR("ThumbCX"), d->thumb_cx);
	iw_set_int(path, defaults, IW_WSTR("ThumbCY"), d->thumb_cy);
	iw_set_bool(path, defaults, IW_WSTR("UseEffects"), d->use_effects);
	iw_set_bool(path, defaults, IW_WSTR("ShowDescriptions"), d->show_descriptions);
	iw_set_bool(path, defaults, IW_WSTR("ZoomThumbnails"), d->zoom_thumbnails);
	iw_set_bool(path, defaults, IW_WSTR("ExifAutoRotate"), d->exif_auto_rotate);
	iw_set_bool(path, defaults, IW_WSTR("DoubleClickShowsFullScreen"), d->double_click_shows_full_screen);
	iw_set_bool(path, defaults, IW_WSTR("ToolTips"), d->tool_tips);
	iw_set_bool(path, defaults, IW_WSTR("Hidden"), d->hidden);
	iw_set_bool(path, defaults, IW_WSTR("Markers"), d->markers);
	iw_set_bool(path, defaults, IW_WSTR("ShortDates"), d->short_dates);
	iw_set_bool(path, defaults, IW_WSTR("WalkFolders"), d->walk_folders);
	iw_set_dword_list(&scratch, path, defaults, IW_WSTR("ViewAnnotations"), &d->view_annotations);
	iw_set_dword_list(&scratch, path, defaults, IW_WSTR("ViewColumns"), &d->view_columns);
	if (rel->palette == IW_PALETTE_MOOD) iw_set_int(path, defaults, IW_WSTR("Mood"), d->mood);
	iw_set_int(path, defaults, IW_WSTR("Resolution"), d->resolution);
	iw_set_dword(path, defaults, IW_WSTR("XPelsPerMeter"), d->x_pels_per_meter);
	iw_set_dword(path, defaults, IW_WSTR("YPelsPerMeter"), d->y_pels_per_meter);
	if (rel->info_panel)
		iw_set_bool(path, defaults, IW_WSTR("ShowDescription"), d->show_description);
	iw_set_int(path, defaults, IW_WSTR("ImageDetailLevel"), d->image_detail_level);
	if (rel->palette == IW_PALETTE_MOOD) iw_set_bool(path, defaults, IW_WSTR("BlackBackground"), d->black_background);
	if (rel->chrome == IW_CHROME_BLACK_SKIN) iw_set_bool(path, defaults, IW_WSTR("BlackSkin"), d->black_skin);
	iw_set_text(path, defaults, IW_WSTR("Capture"), d->capture);

	iw_write_codec(path, IW_WSTR("Settings\\Codec"), &s->codec);

	const iw_search_settings* search = &s->search;
	const iw_wstring search_section = IW_WSTR("Settings\\Search");
	iw_set_text(path, search_section, IW_WSTR("Text"), search->text);
	iw_set_bool(path, search_section, IW_WSTR("OnlyShowImages"), search->only_show_images);
	iw_set_bool(path, search_section, IW_WSTR("Size"), search->size);
	iw_set_bool(path, search_section, IW_WSTR("DateModified"), search->date_modified);
	iw_set_bool(path, search_section, IW_WSTR("DateTaken"), search->date_taken);
	iw_set_int(path, search_section, IW_WSTR("SizeOption"), search->size_option);
	iw_set_int(path, search_section, IW_WSTR("SizeKB"), search->size_kb);
	iw_set_int(path, search_section, IW_WSTR("NumberOfDays"), search->number_of_days);
	iw_set_int(path, search_section, IW_WSTR("Month"), search->month);
	iw_set_int(path, search_section, IW_WSTR("Year"), search->year);

	const iw_wstring rename_section = IW_WSTR("Settings\\Rename");
	iw_set_int(path, rename_section, IW_WSTR("Position"), s->rename.position);
	iw_set_text(path, rename_section, IW_WSTR("Template"), s->rename.name_template);

	iw_set_text(path, IW_WSTR("Settings\\Tags"), IW_WSTR("Tags"), s->tags);

	const iw_wstring root = IW_WSTR("Settings");
	iw_set_int(path, root, IW_WSTR("SplitterPos"), s->splitter_pos);
	iw_set_int(path, root, IW_WSTR("ViewMode"), s->view_mode);
	iw_set_text(path, root, IW_WSTR("DefaultFolder"), s->default_folder);
	if (s->placement.length == sizeof s->placement)
		iw_ini_write_binary(path, root, IW_WSTR("WindowRect"),
		                    (iw_view_u8){(const uint8_t*)&s->placement, sizeof s->placement});

	const iw_wstring normal = IW_WSTR("Settings\\Normal");
	iw_set_int(path, normal, IW_WSTR("SplitterPos"), s->normal_splitter_pos);
	iw_set_text(path, normal, IW_WSTR("Scale"), s->scale);
	iw_set_int(path, normal, IW_WSTR("FolderView"), s->folder_view);
	iw_set_int(path, normal, IW_WSTR("ThumbSize"), s->thumbnail_size);
	iw_set_int(path, normal, IW_WSTR("DescriptionSplitterPos"), s->description_splitter_pos);

	iw_set_int(path, IW_WSTR("Settings\\Edit"), IW_WSTR("SplitterPos"), s->edit_splitter_pos);

	const iw_wstring print = IW_WSTR("Settings\\PrintOptions");
	iw_set_int(path, print, IW_WSTR("SplitterPos"), s->print_splitter_pos);
	iw_write_print(&scratch, path, print, &s->print);

	const iw_wstring copy_to = IW_WSTR("Settings\\CopyToList");
	iw_set_dword(path, copy_to, IW_WSTR("Count"), (uint32_t)s->favourites.count);
	for (size_t i = 0; i < s->favourites.count; ++i)
	{
		wchar_t key[32];
		swprintf_s(key, 32, L"Item %" PRId32, (int32_t)i);
		iw_set_text(path, copy_to, iw_wstring_cstr(key), s->favourites.p[i]);
	}

	iw_write_tools(&scratch, path, s);
	iw_arena_free(&scratch);
}

void iw_settings_load(iw_settings* settings, iw_wstring path)
{
	const iw_release* rel = iw_release_get();
	iw_arena_free(&settings->strings);
	iw_arena_init_growable(&settings->strings, 0);
	settings->path = path;
	iw_settings_defaults(settings);
	iw_settings_read(settings, path, rel);
}
