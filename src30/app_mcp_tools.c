// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: ImageWalker 3.0's standalone item metadata inspection tool (item_info), which reads file size,
// upright dimensions, colour profile, EXIF/camera details, GPS, rating, keywords, and audio/video metadata
// for a path (also via -tool:item_info without a window) or for the first selected item in the window (Agent.cpp).

#include "app_mcp.h"

#include "app.h"
#include "files.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/text/strings.h"
#include "model.h"
#include "model_items.h"
#include "model_location.h"

#include <stdio.h>
#include <string.h>

static dd_string item_kind_name(iw3_item_kind kind)
{
	switch (kind)
	{
	case IW3_ITEM_FOLDER: return iw3_cs("folder");
	case IW3_ITEM_IMAGE: return iw3_cs("image");
	case IW3_ITEM_DOCUMENT: return iw3_cs("document");
	case IW3_ITEM_VIDEO: return iw3_cs("video");
	case IW3_ITEM_AUDIO: return iw3_cs("audio");
	case IW3_ITEM_OTHER: break;
	}
	return iw3_cs("other");
}

static void tool_item_info(void* ctx, ui_agent_call* call)
{
	(void)ctx;
	const dd_string given = ui_agent_arg_text(call, iw3_cs("path"), iw3_string_empty());
	dd_string target = given;

	if (target.len == 0 && iw3_frame_is_open())
	{
		const iw3_view_state* vs = iw3_view_state_instance();
		if (vs->selected.items.count > 0)
		{
			const iw3_item* first = iw3_item_set_at(&vs->selected, 0);
			if (first != NULL)
			{
				target = first->path;
			}
		}
	}

	if (target.len == 0)
	{
		ui_agent_result_fail(ui_agent_call_result(call),
		                     iw3_cs("Pass a file path or select an item in the window first."));
		return;
	}

	sys_file_info info;
	dd_error err = {0};
	if (sys_path_info(target, &info, &err) != DD_OK)
	{
		char msg[IW3_PATH_CAP + 32];
		const int n = snprintf(msg, sizeof msg, "No file at %.*s", (int)target.len, (const char*)target.p);
		ui_agent_result_fail(ui_agent_call_result(call),
		                     n > 0 ? dd_string_make((const uint8_t*)msg, (size_t)n) : iw3_cs("No file at path"));
		return;
	}

	const bool is_dir = info.kind == SYS_KIND_DIRECTORY;
	const iw3_item_kind kind = iw3_classify(target, is_dir);
	iw3_item_metadata meta = iw3_item_metadata_empty();
	if (!is_dir)
	{
		meta = iw3_read_metadata(target);
		if (!meta.has_size)
		{
			meta.size = info.size;
			meta.has_size = true;
		}
	}

	uint8_t profile_buf[IW3_LINE_CAP];
	dd_string profile = iw3_string_empty();
	if (!is_dir && kind == IW3_ITEM_IMAGE)
	{
		profile = iw3_read_colour_profile(target, dd_slice_of(profile_buf, sizeof profile_buf));
	}

	ui_agent_result* result = ui_agent_call_result(call);
	txt_json_writer* json = ui_agent_result_json(result);
	const dd_string fname = sys_path_file_name(target);
	const dd_string kname = item_kind_name(kind);

	uint8_t taken_buf[64];
	dd_string date_taken_text = meta.date_taken;
	if (date_taken_text.len == 0 && meta.taken != 0)
	{
		date_taken_text = iw3_display_taken_text(meta.taken, dd_slice_of(taken_buf, sizeof taken_buf));
	}

	txt_json_writer_object(json);
	txt_json_writer_member_text(json, iw3_cs("path"), target);
	txt_json_writer_member_text(json, iw3_cs("name"), fname);
	txt_json_writer_member_text(json, iw3_cs("kind"), kname);

	if (meta.has_size)
	{
		txt_json_writer_member_integer(json, iw3_cs("size_bytes"), (int64_t)meta.size);
	}
	if (meta.width > 0 && meta.height > 0)
	{
		txt_json_writer_member_integer(json, iw3_cs("width"), (int64_t)meta.width);
		txt_json_writer_member_integer(json, iw3_cs("height"), (int64_t)meta.height);
	}
	iw3_mcp_write_text_if(json, iw3_cs("colour_profile"), profile);
	iw3_mcp_write_text_if(json, iw3_cs("camera"), meta.camera);
	iw3_mcp_write_text_if(json, iw3_cs("lens"), meta.lens);
	iw3_mcp_write_text_if(json, iw3_cs("date_taken"), date_taken_text);
	iw3_mcp_write_text_if(json, iw3_cs("exposure"), meta.exposure_text);
	iw3_mcp_write_text_if(json, iw3_cs("aperture"), meta.aperture_text);
	iw3_mcp_write_text_if(json, iw3_cs("iso"), meta.iso_text);
	iw3_mcp_write_text_if(json, iw3_cs("focal_length"), meta.focal_length_text);
	if (meta.has_duration)
	{
		txt_json_writer_member_number(json, iw3_cs("duration_seconds"), (double)meta.duration / 10000000.0);
	}
	if (meta.video_width > 0 && meta.video_height > 0)
	{
		txt_json_writer_member_integer(json, iw3_cs("video_width"), (int64_t)meta.video_width);
		txt_json_writer_member_integer(json, iw3_cs("video_height"), (int64_t)meta.video_height);
	}
	if (meta.frame_rate > 0.0f)
	{
		txt_json_writer_member_number(json, iw3_cs("frame_rate"), (double)meta.frame_rate);
	}
	iw3_mcp_write_text_if(json, iw3_cs("codec"), meta.video_codec);
	iw3_mcp_write_text_if(json, iw3_cs("title"), meta.title);
	if (meta.has_rating)
	{
		txt_json_writer_member_integer(json, iw3_cs("rating"), (int64_t)meta.rating);
	}
	iw3_mcp_write_text_if(json, iw3_cs("place"), meta.location_place);
	if (!iw3_gps_is_empty(meta.coordinate))
	{
		txt_json_writer_member_number(json, iw3_cs("latitude"), meta.coordinate.latitude);
		txt_json_writer_member_number(json, iw3_cs("longitude"), meta.coordinate.longitude);
	}
	iw3_mcp_write_text_if(json, iw3_cs("description"), meta.description);
	iw3_mcp_write_text_if(json, iw3_cs("artist"), meta.artist);
	iw3_mcp_write_text_if(json, iw3_cs("album"), meta.album);
	iw3_mcp_write_text_if(json, iw3_cs("genre"), meta.genre);
	if (meta.year > 0)
	{
		txt_json_writer_member_integer(json, iw3_cs("year"), (int64_t)meta.year);
	}
	if (meta.keywords.len > 0)
	{
		dd_string kws[64];
		size_t kw_count = 0;
		(void)txt_str_split(meta.keywords, false, txt_str_is_separator, dd_slice_string_make(kws, 64), &kw_count);
		if (kw_count > 0)
		{
			const size_t n = kw_count < 64 ? kw_count : 64;
			txt_json_writer_key(json, iw3_cs("keywords"));
			txt_json_writer_array(json);
			for (size_t i = 0; i < n; ++i)
			{
				txt_json_writer_text(json, kws[i]);
			}
			txt_json_writer_end_array(json);
		}
	}
	txt_json_writer_end_object(json);

	ld_string_buf_add(&result->text, fname);
	ld_string_buf_add(&result->text, iw3_cs(" ("));
	ld_string_buf_add(&result->text, kname);
	ld_string_buf_add(&result->text, iw3_cs(")"));
	if (meta.width > 0 && meta.height > 0)
	{
		ld_string_buf_add(&result->text, iw3_cs(", "));
		iw3_mcp_buf_add_i64(&result->text, (int64_t)meta.width);
		ld_string_buf_add(&result->text, iw3_cs("x"));
		iw3_mcp_buf_add_i64(&result->text, (int64_t)meta.height);
	}
	if (meta.has_size)
	{
		ld_string_buf_add(&result->text, iw3_cs(", "));
		iw3_mcp_buf_add_u64(&result->text, meta.size);
		ld_string_buf_add(&result->text, iw3_cs(" bytes"));
	}
	if (meta.camera.len != 0)
	{
		ld_string_buf_add(&result->text, iw3_cs(", "));
		ld_string_buf_add(&result->text, meta.camera);
	}
	if (date_taken_text.len != 0)
	{
		ld_string_buf_add(&result->text, iw3_cs(", taken "));
		ld_string_buf_add(&result->text, date_taken_text);
	}
}

static const ui_agent_tool iw3_item_tools_table[] = {
	{
		.name = DD_STR("item_info"),
		.title = DD_STR("Read file and media metadata"),
		.description = DD_STR(
			"Reads file size, upright dimensions, colour profile, EXIF/camera details, GPS location, rating, "
			"keywords and audio/video metadata for a full file path (works standalone via -tool:item_info too), "
			"or for the first selected item in the window when path is omitted."),
		.input_schema = DD_STR(
			"{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\","
			"\"description\":\"Optional full path to inspect (defaults to first selected item in the window)\"}},"
			"\"additionalProperties\":false}"),
		.tier = UI_AGENT_TIER_READ,
		.flags = UI_AGENT_TOOL_READ_ONLY | UI_AGENT_TOOL_IDEMPOTENT,
		.run = tool_item_info,
	},
};

const ui_agent_tool* iw3_mcp_item_tools(size_t* count)
{
	if (count != NULL)
	{
		*count = sizeof iw3_item_tools_table / sizeof iw3_item_tools_table[0];
	}
	return iw3_item_tools_table;
}
