/* ImageWalker 2.0, 2.2 and 2.3 in C: the 2.3 info panel of the image pane (WP9). See iw_frames.h. */

#include "iw_frames.h"
#include "resource.h"

#include "iw_app.h"
#include "iw_commands.h"
#include "iw_meta.h"
#include "iw_style.h"
#include "iw_ui.h"

#include <string.h>

/* FrameImageInfo's width, its metadata's margin (paddingLarge on each side), and the detail levels (Settings.h ImageDetailMax). */
#define IW_INFO_WIDTH 220
#define IW_INFO_MARGIN 8
#define IW_INFO_DETAIL_MAX 2
/* The description's placeholder text (FrameEditableText::GetText). */
#define IW_INFO_NO_DESCRIPTION "No description"

static iw_wstring iw_info_text(iw_arena* arena, iw_wstring text)
{
	return iw_arena_wstring(arena, text);
}

/* The legacy AddProperty: a title and a value on a line of their own, when the value is not empty. */
static void iw_info_add_property(iw_wbuf* out, iw_wstring title, iw_wstring value)
{
	if (value.len == 0) return;
	if (out->len != 0) iw_wbuf_add(out, IW_WSTR("\n"));
	iw_wbuf_add(out, title);
	iw_wbuf_add(out, value);
}

/* A description with its line ends as the legacy's GetDescription writes them: CRLF. Bare LF and CR become CRLF. */
static iw_wstring iw_info_description(iw_arena* arena, iw_wstring text)
{
	wchar_t* out;
	size_t i;
	size_t n = 0;

	if (text.len == 0) return text;
	out = (wchar_t*)iw_arena_alloc_uninit(arena, (text.len * 2 + 1) * sizeof(wchar_t), sizeof(wchar_t));
	if (out == NULL) return text;
	for (i = 0; i < text.len; ++i)
	{
		const wchar_t c = text.p[i];

		if (c == L'\r' && i + 1 < text.len && text.p[i + 1] == L'\n') continue;
		if (c == L'\n' || c == L'\r')
		{
			out[n++] = L'\r';
			out[n++] = L'\n';
		}
		else
		{
			out[n++] = c;
		}
	}
	return iw_wstring_make(out, n);
}

/* The file's name, without its folder (the legacy's StripToFilename). */
static iw_wstring iw_info_file_name(iw_wstring path)
{
	size_t i;

	for (i = path.len; i > 0; --i)
	{
		if (path.p[i - 1] == L'\\' || path.p[i - 1] == L'/') return iw_wstring_sub(path, i, path.len - i);
	}
	return path;
}

static void iw_info_layout_fit(iw_info_panel* panel, RECT in)
{
	const int32_t cx = (in.right - in.left) - IW_INFO_MARGIN;
	iw_wstring text = panel->metadata_text;
	const RECT bounds = {0, 0, cx, 1000};

	for (;;)
	{
		const RECT measured = iw_style_measure(IW_FONT_STANDARD, IW_TEXT_NORMAL, text, bounds);
		const int32_t height = measured.bottom - measured.top;
		size_t cut = text.len;
		size_t i;

		if (text.len == 0 || height <= 0) break;
		/* The space the metadata has is the group's rectangle below its frames, measured in the callers' own layout. */
		if (height <= panel->fit_height) break;
		for (i = text.len; i > 0; --i)
		{
			if (text.p[i - 1] == L'\n')
			{
				cut = i - 1;
				break;
			}
		}
		text = cut == text.len ? iw_wstring_make(NULL, 0) : iw_wstring_sub(text, 0, cut);
	}
	panel->metadata.text = text;
}

void iw_info_panel_init(iw_info_panel* panel)
{
	memset(panel, 0, sizeof *panel);
	iw_group_init(&panel->group, IW_WSTR("Image"), false);
	iw_histogram_frame_init(&panel->histogram);
	iw_text_layer_init(&panel->camera, iw_wstring_make(NULL, 0), IW_FONT_STANDARD, IW_TEXT_NORMAL, 0);
	iw_text_layer_init(&panel->description, IW_WSTR(IW_INFO_NO_DESCRIPTION), IW_FONT_STANDARD, IW_TEXT_NORMAL, 0);
	iw_text_layer_init(&panel->metadata, iw_wstring_make(NULL, 0), IW_FONT_STANDARD, IW_TEXT_NORMAL, 0);
	iw_text_layer_init(&panel->close_link, IW_WSTR("Close"), IW_FONT_LINK, IW_TEXT_SINGLE_LINE, IW_COMMAND_IMAGE_INFO);
	iw_text_layer_init(&panel->less_link, IW_WSTR("Less"), IW_FONT_LINK, IW_TEXT_SINGLE_LINE, ID_VIEW_LESSIMAGE);
	iw_text_layer_init(&panel->more_link, IW_WSTR("More"), IW_FONT_LINK, IW_TEXT_SINGLE_LINE, ID_VIEW_ADVANCEDIMAGE);
	panel->items[0] = &panel->histogram.base;
	panel->items[1] = &panel->camera.base;
	panel->items[2] = &panel->description.base;
	panel->items[3] = &panel->metadata.base;
	iw_layer_set_children(&panel->group.frames.base, panel->items, 4);
	iw_arena_init_growable(&panel->text, 0);
	panel->detail_level = 1;
}

void iw_info_panel_free(iw_info_panel* panel)
{
	iw_group_free(&panel->group);
	iw_histogram_frame_free(&panel->histogram);
	iw_arena_free(&panel->text);
}

iw_layer* iw_info_panel_layer(iw_info_panel* panel)
{
	return &panel->group.base;
}

void iw_info_panel_refresh(iw_info_panel* panel, const iw_image* image, iw_wstring file_name, int32_t detail_level)
{
	iw_histogram histogram;
	iw_meta_general general;
	iw_meta_details details;
	iw_meta_camera values;
	iw_error error;
	iw_wbuf camera;
	iw_wbuf metadata;
	iw_wstring title;
	iw_wslice camera_storage;
	iw_wslice metadata_storage;
	wchar_t* camera_chars;
	wchar_t* metadata_chars;
	const size_t chars = 4096;
	iw_wstring description = iw_wstring_make(NULL, 0);
	iw_wstring empty = iw_wstring_make(NULL, 0);

	panel->detail_level = detail_level;
	iw_arena_free(&panel->text);
	iw_arena_init_growable(&panel->text, 0);

	panel->link_count = 0;
	panel->links[panel->link_count++] = &panel->close_link.base;
	if (detail_level > 0) panel->links[panel->link_count++] = &panel->less_link.base;
	if (detail_level < IW_INFO_DETAIL_MAX) panel->links[panel->link_count++] = &panel->more_link.base;
	iw_layer_set_children(&panel->group.links.base, panel->links, panel->link_count);

	memset(&general, 0, sizeof general);
	memset(&details, 0, sizeof details);
	memset(&values, 0, sizeof values);
	bool camera_ok = false;
	if (image != NULL && image->page_count != 0)
	{
		if (iw_meta_read_general(image, &panel->text, &general, &error) != IW_OK)
			iw_log_error(&app.log, IW_WSTR("Could not read the image info panel's general metadata."));
		if (detail_level > 0)
		{
			camera_ok = iw_meta_read_camera(image, &panel->text, &values, &error) == IW_OK;
			if (!camera_ok) iw_log_error(&app.log, IW_WSTR("Could not read the image info panel's camera metadata."));
		}
		if (detail_level >= IW_INFO_DETAIL_MAX &&
		    iw_meta_read_details(image, &panel->text, &details, &error) != IW_OK)
			iw_log_error(&app.log, IW_WSTR("Could not read the image info panel's detailed metadata."));
	}

	title = general.title.len != 0 ? general.title : iw_info_file_name(file_name);
	iw_group_set_title(&panel->group, iw_info_text(&panel->text, title));

	if (image != NULL && image->page_count != 0) iw_image_histogram(image, &histogram);
	else memset(&histogram, 0, sizeof histogram);
	iw_histogram_frame_set(&panel->histogram, &histogram);
	iw_layer_set_visible(&panel->histogram.base, detail_level > 0);

	/* The camera values: the legacy's aperture, ISO, exposure and focal length, each only when the picture states it. */
	camera_chars = (wchar_t*)iw_arena_alloc_uninit(&panel->text, chars * sizeof(wchar_t), sizeof(wchar_t));
	metadata_chars = (wchar_t*)iw_arena_alloc_uninit(&panel->text, chars * sizeof(wchar_t), sizeof(wchar_t));
	camera_storage.p = camera_chars;
	camera_storage.len = camera_chars != NULL ? chars : 0;
	metadata_storage.p = metadata_chars;
	metadata_storage.len = metadata_chars != NULL ? chars : 0;
	camera = iw_wbuf_make(camera_storage);
	metadata = iw_wbuf_make(metadata_storage);
	if (camera_ok)
	{
		wchar_t cell[128];
		const iw_wslice storage = {cell, sizeof cell / sizeof cell[0]};
		iw_info_add_property(&camera, IW_WSTR("Aperture: "), iw_meta_format_camera(&values, IW_CAMERA_APERTURE, storage));
		iw_info_add_property(&camera, IW_WSTR("ISO: "), iw_meta_format_camera(&values, IW_CAMERA_ISO, storage));
		iw_info_add_property(&camera, IW_WSTR("Exposure: "), iw_meta_format_camera(&values, IW_CAMERA_EXPOSURE, storage));
		iw_info_add_property(&camera, IW_WSTR("Focal Length: "),
		                     iw_meta_format_camera(&values, IW_CAMERA_FOCAL_LENGTH, storage));
	}
	iw_text_layer_init(&panel->camera, iw_wbuf_text(&camera), IW_FONT_STANDARD, IW_TEXT_NORMAL, 0);
	iw_layer_set_visible(&panel->camera.base, detail_level > 0);

	description = iw_info_description(&panel->text, general.description);
	if (description.len == 0) description = IW_WSTR(IW_INFO_NO_DESCRIPTION);
	iw_text_layer_init(&panel->description, description, IW_FONT_STANDARD, IW_TEXT_NORMAL, 0);

	/* All seventeen lines from FrameImageInfo::BuildMetaData, in its order. */
	iw_info_add_property(&metadata, IW_WSTR("Title: "), general.title);
	iw_info_add_property(&metadata, IW_WSTR("Object Name: "), general.object_name);
	iw_info_add_property(&metadata, IW_WSTR("Tags: "), general.tags);
	iw_info_add_property(&metadata, IW_WSTR("Category: "), details.category);
	iw_info_add_property(&metadata, IW_WSTR("Sub Category: "), general.sub_category);
	iw_info_add_property(&metadata, IW_WSTR("Date Created: "), details.date_created);
	iw_info_add_property(&metadata, IW_WSTR("Byline: "), general.byline);
	iw_info_add_property(&metadata, IW_WSTR("Byline Title: "), details.byline_title);
	iw_info_add_property(&metadata, IW_WSTR("Caption Writer: "), details.caption_writer);
	iw_info_add_property(&metadata, IW_WSTR("Credit: "), details.credit);
	iw_info_add_property(&metadata, IW_WSTR("Source: "), details.source);
	iw_info_add_property(&metadata, IW_WSTR("Copyright: "), general.copyright);
	iw_info_add_property(&metadata, IW_WSTR("City: "), details.city);
	iw_info_add_property(&metadata, IW_WSTR("Province/State: "), details.province_or_state);
	iw_info_add_property(&metadata, IW_WSTR("Country: "), details.country_name);
	iw_info_add_property(&metadata, IW_WSTR("Instructions: "), details.special_instructions);
	iw_info_add_property(&metadata, IW_WSTR("Transmission Ref: "), details.transmission_reference);
	panel->metadata_text = iw_wbuf_text(&metadata);
	iw_text_layer_init(&panel->metadata, empty, IW_FONT_STANDARD, IW_TEXT_NORMAL, 0);
	iw_layer_set_visible(&panel->metadata.base, detail_level >= IW_INFO_DETAIL_MAX);
}

void iw_info_panel_layout(iw_info_panel* panel, RECT in)
{
	RECT r = in;

	r.right = r.left + IW_INFO_WIDTH;
	if (panel->metadata.base.visible)
	{
		panel->metadata.text = iw_wstring_make(NULL, 0);
		iw_layer_layout(&panel->group.base, r);
		panel->fit_height = in.bottom - panel->group.base.rect.bottom;
		iw_info_layout_fit(panel, r);
	}
	iw_layer_layout(&panel->group.base, r);
}
