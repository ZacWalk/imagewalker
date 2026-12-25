// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Regression coverage of EXIF orientation and of the metadata saves carry over (PhotoOrientationTests.h).

#include "test.h"

#include "app_undo.h"
#include "files.h"
#include "iw3_base.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/transfer.h"
#include "libfiles/encode.h"
#include "metadata.h"
#include "test_fixtures.h"
#include "view_batch.h"
#include "view_edit.h"
#include "view_list.h"

#include <stdio.h>
#include <string.h>

static const uint32_t* image_pixels(const iw3_image* img)
{
	return (const uint32_t*)img->pixels.pixels;
}

static size_t image_pixel_count(const iw3_image* img)
{
	return (size_t)img->pixels.width * (size_t)img->pixels.height;
}

static bool pixels_eq(const iw3_image* img, const uint32_t* expected, size_t count)
{
	if (img == NULL || image_pixel_count(img) != count)
	{
		return false;
	}
	return memcmp(img->pixels.pixels, expected, count * sizeof(uint32_t)) == 0;
}

static void remove_tree(dd_string path)
{
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 4096);
	const dd_view_string paths = {&path, 1};
	sys_transfer_result res = {0};
	(void)sys_delete_items(paths, SYS_DELETE_PERMANENT, NULL, &scratch, &res, NULL);
	dd_arena_free(&scratch);
}

static bool carry_metadata(dd_view_u8 source, dd_view_u8 encoded, int32_t width, int32_t height, iw3_array* out)
{
	iw3_array_clear(out);
	if (width <= 0 || height <= 0)
	{
		return false;
	}
	dd_arena mf_arena;
	dd_arena_init_growable(&mf_arena, iw3_alloc(), 16384);
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 16384);
	dd_memory_file mf;
	dd_memory_file_growable(&mf, &mf_arena);
	const dd_file_writer writer = dd_memory_file_writer(&mf);
	const dd_status s = lf_carry_jpeg_metadata(source, encoded, (uint32_t)width, (uint32_t)height, iw3_alloc(),
	                                           &scratch, &writer, NULL);
	bool ok = false;
	if (s == DD_OK)
	{
		const dd_view_u8 bytes = dd_memory_file_bytes(&mf);
		ok = iw3_array_append(out, bytes) == DD_OK;
	}
	dd_arena_free(&scratch);
	dd_arena_free(&mf_arena);
	return ok;
}

static bool header_of(dd_view_u8 bytes, iw3_array* out)
{
	iw3_array_clear(out);
	if (bytes.len == 0)
	{
		return false;
	}
	dd_memory_file in_mf;
	dd_memory_file_fixed(&in_mf, dd_slice_u8_make((uint8_t*)(uintptr_t)bytes.p, bytes.len), bytes.len);
	const dd_file_reader reader = dd_memory_file_reader(&in_mf);
	dd_arena out_arena;
	dd_arena_init_growable(&out_arena, iw3_alloc(), 16384);
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 16384);
	dd_memory_file out_mf;
	dd_memory_file_growable(&out_mf, &out_arena);
	const dd_file_writer writer = dd_memory_file_writer(&out_mf);
	const dd_status s = lf_read_jpeg_header(&reader, iw3_alloc(), &scratch, &writer, NULL);
	bool ok = false;
	if (s == DD_OK)
	{
		const dd_view_u8 hdr = dd_memory_file_bytes(&out_mf);
		ok = iw3_array_append(out, hdr) == DD_OK;
	}
	dd_arena_free(&scratch);
	dd_arena_free(&out_arena);
	return ok;
}

static void append_payload(iw3_array* out, dd_view_u8 a, dd_view_u8 b)
{
	iw3_array_clear(out);
	(void)iw3_array_append(out, a);
	(void)iw3_array_append(out, b);
}

static bool bytes_starts_with(dd_view_u8 bytes, const void* prefix, size_t prefix_len)
{
	return bytes.len >= prefix_len && memcmp(bytes.p, prefix, prefix_len) == 0;
}

static const iw3_test_jpeg_segment* find_segment(const iw3_array* segments, uint8_t marker, const void* prefix,
                                                 size_t prefix_len)
{
	for (size_t i = 0; i < segments->count; ++i)
	{
		const iw3_test_jpeg_segment* seg = (const iw3_test_jpeg_segment*)iw3_array_at(segments, i);
		if (seg->marker == marker && bytes_starts_with(iw3_array_bytes(&seg->payload), prefix, prefix_len))
		{
			return seg;
		}
	}
	return NULL;
}

static size_t count_marker(const iw3_array* segments, uint8_t marker)
{
	size_t n = 0;
	for (size_t i = 0; i < segments->count; ++i)
	{
		const iw3_test_jpeg_segment* seg = (const iw3_test_jpeg_segment*)iw3_array_at(segments, i);
		if (seg->marker == marker)
		{
			++n;
		}
	}
	return n;
}

static size_t find_bytes(dd_view_u8 haystack, const void* needle, size_t needle_len)
{
	if (needle_len == 0 || haystack.len < needle_len)
	{
		return haystack.len;
	}
	for (size_t i = 0; i + needle_len <= haystack.len; ++i)
	{
		if (memcmp(haystack.p + i, needle, needle_len) == 0)
		{
			return i;
		}
	}
	return haystack.len;
}

static bool keeps_camera_props(dd_string path, dd_string expected_note)
{
	char buf[256];
	dd_string v = iw3_test_property_text(path, "/app1/ifd/{ushort=271}", dd_slice_of(buf, sizeof buf));
	if (!dd_string_eq(v, iw3_cs("TestCam")))
	{
		return false;
	}
	v = iw3_test_property_text(path, "/app1/ifd/exif/{ushort=36867}", dd_slice_of(buf, sizeof buf));
	if (!dd_string_eq(v, iw3_cs("2025:07:14 10:20:30")))
	{
		return false;
	}
	v = iw3_test_property_text(path, "/app1/ifd/gps/{ushort=1}", dd_slice_of(buf, sizeof buf));
	if (!dd_string_eq(v, iw3_cs("N")))
	{
		return false;
	}
	v = iw3_test_property_text(path, "/app1/ifd/exif/{ushort=37500}", dd_slice_of(buf, sizeof buf));
	return dd_string_eq(v, expected_note);
}

static bool upright_rgb_profile(dd_string path, dd_string srgb)
{
	if (srgb.len == 0)
	{
		return true;
	}
	iw3_array spaces;
	iw3_array_init(&spaces, sizeof(dd_string));
	iw3_test_profile_spaces(path, &spaces);
	const bool ok = spaces.count == 1 && dd_string_eq(*(const dd_string*)iw3_array_at(&spaces, 0), iw3_cs("RGB "));
	iw3_array_free(&spaces);
	return ok;
}

void iw3_test_photo_orientation(dd_test* t)
{
	iw3_section(t, "EXIF orientation turns every decode upright");

	iw3_image* stored = iw3_image_create(DD_PIXEL_BGRA8, 3, 2);
	if (stored == NULL)
	{
		iw3_check(t, false, "stored test image allocated");
		return;
	}
	for (uint32_t i = 0; i < 6; ++i)
	{
		((uint32_t*)stored->pixels.pixels)[i] = i;
	}
	static const uint32_t upright[9][6] = {
		{0, 0, 0, 0, 0, 0},
		{0, 1, 2, 3, 4, 5},
		{2, 1, 0, 5, 4, 3},
		{5, 4, 3, 2, 1, 0},
		{3, 4, 5, 0, 1, 2},
		{0, 3, 1, 4, 2, 5},
		{3, 0, 4, 1, 5, 2},
		{5, 2, 4, 1, 3, 0},
		{2, 5, 1, 4, 0, 3},
	};
	bool every_orientation = true;
	for (int orientation = 1; orientation <= 8; ++orientation)
	{
		const iw3_image* image = iw3_orient_upright(stored, (dd_orientation)orientation);
		const bool sideways = orientation >= 5;
		every_orientation = every_orientation && image != NULL && pixels_eq(image, upright[orientation], 6) &&
		                    image->pixels.width == (sideways ? 2 : 3) &&
		                    image->pixels.height == (sideways ? 3 : 2);
		iw3_image_release(image);
	}
	iw3_check(t, every_orientation,
	          "all eight EXIF orientations turn stored pixels upright and swap the dimensions of 5 to 8");

	const iw3_image* unknown0 = iw3_orient_upright(stored, (dd_orientation)0);
	const iw3_image* unknown9 = iw3_orient_upright(stored, (dd_orientation)9);
	iw3_check(t,
	          unknown0 != NULL && unknown9 != NULL && pixels_eq(unknown0, image_pixels(stored), 6) &&
	              pixels_eq(unknown9, image_pixels(stored), 6) && unknown0->pixels.width == 3,
	          "orientation values outside 1 to 8 leave the pixels as stored");
	iw3_image_release(unknown0);
	iw3_image_release(unknown9);

	iw3_image malformed = *stored;
	malformed.pixels.stride = 4;
	const iw3_image* refused = iw3_orient_upright(&malformed, DD_ORIENTATION_RIGHT_TOP);
	iw3_check(t, refused == NULL && malformed.pixels.width == 3,
	          "a pixel buffer smaller than its dimensions is refused unchanged");
	iw3_image_release(refused);
	iw3_image_release(stored);

	iw3_image* large = iw3_image_create(DD_PIXEL_BGRA8, 70, 45);
	if (large == NULL)
	{
		iw3_check(t, false, "large test image allocated");
		return;
	}
	for (int32_t y = 0; y < 45; ++y)
	{
		for (int32_t x = 0; x < 70; ++x)
		{
			((uint32_t*)large->pixels.pixels)[(size_t)y * 70 + (size_t)x] = (uint32_t)(y * 1000 + x);
		}
	}
	bool tiled = true;
	for (int orientation = 5; orientation <= 8; ++orientation)
	{
		const iw3_image* image = iw3_orient_upright(large, (dd_orientation)orientation);
		tiled = tiled && image != NULL && image->pixels.width == 45 && image->pixels.height == 70;
		for (int32_t y = 0; tiled && y < image->pixels.height; ++y)
		{
			for (int32_t x = 0; tiled && x < image->pixels.width; ++x)
			{
				const int32_t source_x = orientation <= 6 ? y : large->pixels.width - 1 - y;
				const int32_t source_y = (orientation == 5 || orientation == 8) ? x : large->pixels.height - 1 - x;
				tiled = image_pixels(image)[(size_t)y * (size_t)image->pixels.width + (size_t)x] ==
				        (uint32_t)(source_y * 1000 + source_x);
			}
		}
		iw3_image_release(image);
	}
	iw3_check(t, tiled, "turning an image larger than one tile maps every pixel");
	iw3_image_release(large);

	if (!iw3_test_photo_writer_available())
	{
		iw3_skip(t, "Orientation of photos on disk: the fixture photos are written through Windows Imaging Component.");
		return;
	}

	uint8_t root_buf[IW3_PATH_CAP];
	const dd_string root = iw3_test_fixture_folder("iw30-orientation-tests", dd_slice_of(root_buf, sizeof root_buf));
	dd_error err = {0};
	if (root.len == 0 || sys_dir_create(root, &err) != DD_OK)
	{
		iw3_check(t, false, "the orientation fixture directory can be reserved");
		return;
	}

	iw3_image* pattern = iw3_image_create(DD_PIXEL_BGRA8, 6, 4);
	for (uint32_t index = 0; index < 24; ++index)
	{
		((uint32_t*)pattern->pixels.pixels)[index] = UINT32_C(0xff000000) | (index * UINT32_C(0x0a0907));
	}

	bool decoded = true;
	bool sized = true;
	bool thumbnails = true;
	bool areas = true;
	for (int orientation = 1; orientation <= 8; ++orientation)
	{
		char path_buf[IW3_PATH_CAP];
		const int pn = snprintf(path_buf, sizeof path_buf, "%.*s/orientation-%d.tif", (int)root.len,
		                        (const char*)root.p, orientation);
		const dd_string path = pn > 0 ? dd_string_make((const uint8_t*)path_buf, (size_t)pn) : iw3_string_empty();
		iw3_test_photo photo;
		memset(&photo, 0, sizeof photo);
		photo.container = IW3_TEST_CONTAINER_TIFF;
		photo.orientation = orientation;
		if (!iw3_test_write_photo(path, pattern, &photo))
		{
			decoded = false;
			continue;
		}
		const iw3_image* expected = iw3_orient_upright(pattern, (dd_orientation)orientation);
		iw3_image* image = iw3_load_image(path);
		decoded = decoded && expected != NULL && image != NULL &&
		          (int)iw3_read_orientation(path) == orientation &&
		          pixels_eq(image, image_pixels(expected), image_pixel_count(expected)) &&
		          image->pixels.width == expected->pixels.width &&
		          image->pixels.height == expected->pixels.height;
		int32_t width = 0;
		int32_t height = 0;
		sized = sized && expected != NULL && iw3_read_dimensions(path, &width, &height) &&
		        width == expected->pixels.width && height == expected->pixels.height;
		iw3_image* thumbnail = iw3_load_thumbnail(path, 3, 3);
		const bool sideways = orientation >= 5;
		thumbnails = thumbnails && thumbnail != NULL && thumbnail->pixels.width == (sideways ? 2 : 3) &&
		             thumbnail->pixels.height == (sideways ? 3 : 2) && image_pixel_count(thumbnail) == 6;
		iw3_image* area = iw3_load_image_for_area(path, 1, 1);
		areas = areas && area != NULL && area->pixels.width == (sideways ? 1 : 2) &&
		        area->pixels.height == (sideways ? 2 : 1) && image_pixel_count(area) == 2;
		iw3_image_release(area);
		iw3_image_release(thumbnail);
		iw3_image_release(image);
		iw3_image_release(expected);
	}
	iw3_image_release(pattern);
	iw3_check(t, decoded, "full decodes of TIFF photos in all eight orientations are upright and exact");
	iw3_check(t, sized, "dimension probes report the upright size, as sorting and Convert's review need");
	iw3_check(t, thumbnails, "thumbnails fit their bound once upright and report the upright full size");
	iw3_check(t, areas, "scaled viewer decodes are upright and report the upright full size");

	iw3_image* halves = iw3_image_create(DD_PIXEL_BGRA8, 32, 16);
	for (int32_t y = 0; y < 16; ++y)
	{
		for (int32_t x = 0; x < 32; ++x)
		{
			((uint32_t*)halves->pixels.pixels)[(size_t)y * 32 + (size_t)x] =
				x < 16 ? UINT32_C(0xffff0000) : UINT32_C(0xff0000ff);
		}
	}
	char camera_buf[IW3_PATH_CAP];
	const int cn = snprintf(camera_buf, sizeof camera_buf, "%.*s/camera.jpg", (int)root.len, (const char*)root.p);
	const dd_string camera = cn > 0 ? dd_string_make((const uint8_t*)camera_buf, (size_t)cn) : iw3_string_empty();
	iw3_test_photo photo;
	memset(&photo, 0, sizeof photo);
	photo.container = IW3_TEST_CONTAINER_JPEG;
	photo.orientation = 6;
	iw3_check(t, iw3_test_write_photo(camera, halves, &photo), "a JPEG stored on its side can be written");
	iw3_image* turned = iw3_load_image(camera);
	bool top_red = false;
	bool bottom_not_red = false;
	if (turned != NULL && turned->pixels.width == 16 && turned->pixels.height == 32)
	{
		const uint32_t p1 = image_pixels(turned)[4 * 16 + 8];
		const uint32_t p2 = image_pixels(turned)[28 * 16 + 8];
		top_red = ((p1 >> 16) & 0xff) > 200 && (p1 & 0xff) < 60;
		bottom_not_red = !(((p2 >> 16) & 0xff) > 200 && (p2 & 0xff) < 60);
	}
	iw3_check(t, turned != NULL && turned->pixels.width == 16 && turned->pixels.height == 32 &&
	                 image_pixel_count(turned) == 512 && top_red && bottom_not_red,
	          "a JPEG with orientation 6 is shown turned clockwise");
	iw3_image_release(turned);
	iw3_image_release(halves);
	remove_tree(root);
}

typedef struct metadata_carry_storage
{
	char root[IW3_PATH_CAP];
	char history[512];
	char plain[512];
	char carried[512];
	char missing[512];
	char sideways[512];
	char copy[512];
	char conv_png[512];
	char conv_jpg[512];
	char vanished[512];
	char unsourced[512];
	char bitmap[512];
	char tiff[512];
	char tiff_copy[512];
	char png[512];
	char png_copy[512];
	char edited[512];
	char backup[512];
	iw3_task_plan plan;
} metadata_carry_storage;

void iw3_test_metadata_carry(dd_test* t)
{
	iw3_section(t, "Saves carry metadata and reset the orientation");

	metadata_carry_storage* const storage = dd_alloc(t->alloc, sizeof *storage);
	iw3_check(t, storage != NULL, "metadata fixture storage is available");
	if (storage == NULL)
	{
		return;
	}

	const dd_string root = iw3_test_fixture_folder("iw30-metadata-carry-tests",
	                                               dd_slice_of(storage->root, sizeof storage->root));
	dd_error err = {0};
	if (root.len == 0 || sys_dir_create(root, &err) != DD_OK)
	{
		iw3_check(t, false, "the metadata fixture directory can be reserved");
		dd_free(t->alloc, storage, sizeof *storage);
		return;
	}

	snprintf(storage->history, sizeof storage->history, "%.*s/undo-history", (int)root.len, (const char*)root.p);
	iw3_undo_history* const local_hist = iw3_undo_history_create(iw3_cs(storage->history), NULL);
	iw3_undo_history* const prev_hist = local_hist != NULL ? iw3_undo_set_history(local_hist) : NULL;

	iw3_image* square = iw3_image_create(DD_PIXEL_BGRA8, 16, 16);
	for (size_t i = 0; i < 256; ++i)
	{
		((uint32_t*)square->pixels.pixels)[i] = UINT32_C(0xff336699);
	}
	snprintf(storage->plain, sizeof storage->plain, "%.*s/plain.jpg", (int)root.len, (const char*)root.p);
	const dd_string plain = iw3_cs(storage->plain);
	const iw3_file_encode_params defaults = iw3_file_encode_params_default();
	iw3_check(t, iw3_save_image(square, plain, IW3_SAVE_JPEG, &defaults, true, NULL, NULL, NULL, dd_slice_u8_make(NULL, 0)),
	          "a re-encoded JPEG fixture can be written");

	iw3_array encoded;
	iw3_array_init(&encoded, sizeof(uint8_t));
	(void)iw3_test_read_bytes(plain, &encoded);

	iw3_array source;
	iw3_array_init(&source, sizeof(uint8_t));
	const uint8_t soi[2] = {0xFF, 0xD8};
	(void)iw3_array_append(&source, dd_view_of(soi, sizeof soi));

	iw3_array seg_buf;
	iw3_array_init(&seg_buf, sizeof(uint8_t));

	static const uint8_t jfif_hdr[5] = {'J', 'F', 'I', 'F', 0};
	static const uint8_t jfif_body[12] = {0x01, 0x02, 0x01, 0x00, 0x48, 0x00, 0x48, 0x01, 0x01, 0x10, 0x20, 0x30};
	append_payload(&seg_buf, dd_view_of(jfif_hdr, sizeof jfif_hdr), dd_view_of(jfif_body, sizeof jfif_body));
	iw3_test_append_segment(&source, 0xE0, iw3_array_bytes(&seg_buf));

	iw3_array exif_le;
	iw3_array_init(&exif_le, sizeof(uint8_t));
	iw3_test_exif_segment(&exif_le, true, 3, 8);
	iw3_test_append_segment(&source, 0xE1, iw3_array_bytes(&exif_le));

	static const uint8_t xmp_hdr[29] = "http://ns.adobe.com/xap/1.0/";
	static const char xmp_body[] =
		"<rdf:Description tiff:Orientation=\"6\"/><tiff:Orientation>8</tiff:Orientation>";
	append_payload(&seg_buf, dd_view_of(xmp_hdr, 29), dd_view_of((const uint8_t*)xmp_body, sizeof xmp_body - 1));
	iw3_test_append_segment(&source, 0xE1, iw3_array_bytes(&seg_buf));

	uint8_t profile[128];
	memset(profile, 0, sizeof profile);
	memcpy(profile + 16, "RGB ", 4);
	static const uint8_t icc_hdr[14] = {'I', 'C', 'C', '_', 'P', 'R', 'O', 'F', 'I', 'L', 'E', 0, 1, 1};
	append_payload(&seg_buf, dd_view_of(icc_hdr, sizeof icc_hdr), dd_view_of(profile, sizeof profile));
	iw3_test_append_segment(&source, 0xE2, iw3_array_bytes(&seg_buf));

	static const uint8_t mpf_hdr[4] = {'M', 'P', 'F', 0};
	static const uint8_t mpf_body[4] = {'M', 'M', 0, '*'};
	append_payload(&seg_buf, dd_view_of(mpf_hdr, 4), dd_view_of(mpf_body, 4));
	iw3_test_append_segment(&source, 0xE2, iw3_array_bytes(&seg_buf));

	static const uint8_t ps_hdr[14] = {'P', 'h', 'o', 't', 'o', 's', 'h', 'o', 'p', ' ', '3', '.', '0', 0};
	static const uint8_t ps_body[4] = {'8', 'B', 'I', 'M'};
	append_payload(&seg_buf, dd_view_of(ps_hdr, 14), dd_view_of(ps_body, 4));
	iw3_test_append_segment(&source, 0xED, iw3_array_bytes(&seg_buf));

	static const uint8_t adobe_hdr[5] = {'A', 'd', 'o', 'b', 'e'};
	static const uint8_t adobe_body[6] = {0x00, 0x64, 0x00, 0x00, 0x00, 0x01};
	append_payload(&seg_buf, dd_view_of(adobe_hdr, 5), dd_view_of(adobe_body, 6));
	iw3_test_append_segment(&source, 0xEE, iw3_array_bytes(&seg_buf));

	static const char comment[] = "kept comment";
	iw3_test_append_segment(&source, 0xFE, dd_view_of((const uint8_t*)comment, sizeof comment - 1));

	uint8_t dqt[65];
	memset(dqt, 1, sizeof dqt);
	iw3_test_append_segment(&source, 0xDB, dd_view_of(dqt, sizeof dqt));

	iw3_array carried;
	iw3_array_init(&carried, sizeof(uint8_t));
	(void)carry_metadata(iw3_array_bytes(&source), iw3_array_bytes(&encoded), 20, 70000, &carried);

	iw3_array segments;
	iw3_array_init(&segments, sizeof(iw3_test_jpeg_segment));
	iw3_test_header_segments(iw3_array_bytes(&carried), &segments);

	const iw3_test_jpeg_segment* jfif = find_segment(&segments, 0xE0, "JFIF\0", 5);
	const iw3_test_jpeg_segment* exif = find_segment(&segments, 0xE1, "Exif\0\0", 6);
	const iw3_test_jpeg_segment* xmp = find_segment(&segments, 0xE1, "http://ns.adobe.com/xap/1.0/", 28);
	iw3_check(t,
	          carried.count > 0 && segments.count > 0 &&
	              ((const iw3_test_jpeg_segment*)iw3_array_at(&segments, 0))->marker == 0xE0 && jfif != NULL &&
	              jfif->payload.count == 14 && jfif->payload.p[12] == 0 && jfif->payload.p[13] == 0 &&
	              jfif->payload.p[9] == 0x48,
	          "the JFIF segment leads, keeps its density and loses its thumbnail");
	iw3_check(t,
	          exif != NULL && iw3_test_read_number(iw3_array_bytes(&exif->payload), 24, 2, true) == 1 &&
	              iw3_test_read_number(iw3_array_bytes(&exif->payload), 40, 4, true) == 0,
	          "EXIF orientation becomes 1 and the stale thumbnail directory is unlinked");
	iw3_check(t,
	          exif != NULL && iw3_test_read_number(iw3_array_bytes(&exif->payload), 54, 2, true) == 20 &&
	              iw3_test_read_number(iw3_array_bytes(&exif->payload), 66, 4, true) == 70000,
	          "EXIF pixel dimensions follow the new pixels, in SHORT and LONG entries alike");
	iw3_check(t, exif != NULL && exif->payload.count == exif_le.count,
	          "the EXIF block is corrected in place, never re-serialised");
	const dd_view_u8 xmp_bytes = xmp != NULL ? iw3_array_bytes(&xmp->payload) : iw3_bytes_empty();
	const bool xmp_attr = find_bytes(xmp_bytes, "tiff:Orientation=\"1\"", 20) < xmp_bytes.len;
	const bool xmp_elem = find_bytes(xmp_bytes, "<tiff:Orientation>1<", 20) < xmp_bytes.len;
	iw3_check(t, xmp_attr && xmp_elem, "XMP orientation becomes 1 in both attribute and element form");
	iw3_check(t,
	          find_segment(&segments, 0xE2, "ICC_PROFILE\0", 12) != NULL &&
	              find_segment(&segments, 0xE2, "MPF\0", 4) == NULL &&
	              find_segment(&segments, 0xED, "Photoshop 3.0", 13) != NULL &&
	              find_segment(&segments, 0xEE, "Adobe", 5) == NULL &&
	              find_segment(&segments, 0xFE, "kept comment", 12) != NULL,
	          "an RGB profile, IPTC and comments are kept; the multi-picture index and Adobe transform are dropped");

	iw3_array enc_segments;
	iw3_array_init(&enc_segments, sizeof(iw3_test_jpeg_segment));
	iw3_test_header_segments(iw3_array_bytes(&encoded), &enc_segments);
	const size_t tables = count_marker(&segments, 0xDB);
	const size_t encoded_tables = count_marker(&enc_segments, 0xDB);
	const bool tail_eq = encoded.count >= 64 && carried.count >= 64 &&
	                     memcmp(encoded.p + encoded.count - 64, carried.p + carried.count - 64, 64) == 0;
	iw3_check(t, tables == encoded_tables && tail_eq,
	          "the quantisation tables and scan come from the new encoding, not the source");
	iw3_test_header_segments_free(&enc_segments);
	iw3_test_header_segments_free(&segments);

	snprintf(storage->carried, sizeof storage->carried, "%.*s/carried.jpg", (int)root.len, (const char*)root.p);
	const dd_string carried_path = iw3_cs(storage->carried);
	iw3_image* carried_img = NULL;
	bool carried_ok = iw3_test_write_bytes(carried_path, iw3_array_bytes(&carried));
	if (carried_ok)
	{
		carried_img = iw3_load_image(carried_path);
		char thumb_buf[64];
		const dd_string thumb =
			iw3_test_property_text(carried_path, "/app1/thumb/{ushort=513}", dd_slice_of(thumb_buf, sizeof thumb_buf));
		carried_ok = carried_img != NULL && carried_img->pixels.width == 16 &&
		             iw3_read_orientation(carried_path) == DD_ORIENTATION_TOP_LEFT &&
		             (!iw3_test_photo_writer_available() || thumb.len == 0);
	}
	iw3_image_release(carried_img);
	iw3_check(t, carried_ok, "the carried JPEG decodes, reads as upright and has no thumbnail");

	iw3_array big_endian;
	iw3_array_init(&big_endian, sizeof(uint8_t));
	(void)iw3_array_copy(&big_endian, &source);
	const size_t exif_at = find_bytes(iw3_array_bytes(&big_endian), "Exif\0\0", 6);
	iw3_array motorola;
	iw3_array_init(&motorola, sizeof(uint8_t));
	iw3_test_exif_segment(&motorola, false, 3, 8);
	if (exif_at + motorola.count <= big_endian.count)
	{
		memcpy(big_endian.p + exif_at, motorola.p, motorola.count);
	}
	iw3_array carried_motorola_bytes;
	iw3_array_init(&carried_motorola_bytes, sizeof(uint8_t));
	(void)carry_metadata(iw3_array_bytes(&big_endian), iw3_array_bytes(&encoded), 20, 30, &carried_motorola_bytes);
	iw3_array carried_motorola;
	iw3_array_init(&carried_motorola, sizeof(iw3_test_jpeg_segment));
	iw3_test_header_segments(iw3_array_bytes(&carried_motorola_bytes), &carried_motorola);
	const iw3_test_jpeg_segment* motorola_exif = find_segment(&carried_motorola, 0xE1, "Exif\0\0", 6);
	iw3_check(t,
	          motorola_exif != NULL &&
	              iw3_test_read_number(iw3_array_bytes(&motorola_exif->payload), 24, 2, false) == 1 &&
	              iw3_test_read_number(iw3_array_bytes(&motorola_exif->payload), 54, 2, false) == 20 &&
	              iw3_test_read_number(iw3_array_bytes(&motorola_exif->payload), 66, 4, false) == 30,
	          "big-endian EXIF is corrected in its own byte order");
	iw3_test_header_segments_free(&carried_motorola);
	iw3_array_free(&carried_motorola_bytes);
	iw3_array_free(&motorola);
	iw3_array_free(&big_endian);

	iw3_array grey;
	iw3_array_init(&grey, sizeof(uint8_t));
	(void)iw3_array_copy(&grey, &source);
	const size_t profile_at = find_bytes(iw3_array_bytes(&grey), "RGB ", 4);
	if (profile_at + 4 <= grey.count)
	{
		memcpy(grey.p + profile_at, "GRAY", 4);
	}
	iw3_array grey_carried;
	iw3_array_init(&grey_carried, sizeof(uint8_t));
	(void)carry_metadata(iw3_array_bytes(&grey), iw3_array_bytes(&encoded), 16, 16, &grey_carried);
	iw3_array grey_segments;
	iw3_array_init(&grey_segments, sizeof(iw3_test_jpeg_segment));
	iw3_test_header_segments(iw3_array_bytes(&grey_carried), &grey_segments);
	iw3_check(t, grey_segments.count > 0 && find_segment(&grey_segments, 0xE2, "ICC_PROFILE\0", 12) == NULL,
	          "a profile that does not describe RGB is not attached to RGB pixels");
	iw3_test_header_segments_free(&grey_segments);
	iw3_array_free(&grey_carried);
	iw3_array_free(&grey);

	iw3_array bad_exif;
	iw3_array_init(&bad_exif, sizeof(uint8_t));
	(void)iw3_array_append(&bad_exif, dd_view_of(soi, sizeof soi));
	iw3_array tmp_exif;
	iw3_array_init(&tmp_exif, sizeof(uint8_t));
	iw3_test_exif_segment(&tmp_exif, true, 3, 4000);
	iw3_test_append_segment(&bad_exif, 0xE1, iw3_array_bytes(&tmp_exif));
	iw3_test_append_segment(&bad_exif, 0xFE, dd_view_of((const uint8_t*)"note", 4));

	iw3_array ascii_orient;
	iw3_array_init(&ascii_orient, sizeof(uint8_t));
	(void)iw3_array_append(&ascii_orient, dd_view_of(soi, sizeof soi));
	iw3_test_exif_segment(&tmp_exif, true, 2, 8);
	iw3_test_append_segment(&ascii_orient, 0xE1, iw3_array_bytes(&tmp_exif));

	iw3_array bad_carried;
	iw3_array_init(&bad_carried, sizeof(uint8_t));
	(void)carry_metadata(iw3_array_bytes(&bad_exif), iw3_array_bytes(&encoded), 16, 16, &bad_carried);
	iw3_array bad_segments;
	iw3_array_init(&bad_segments, sizeof(iw3_test_jpeg_segment));
	iw3_test_header_segments(iw3_array_bytes(&bad_carried), &bad_segments);

	iw3_array ascii_carried;
	iw3_array_init(&ascii_carried, sizeof(uint8_t));
	(void)carry_metadata(iw3_array_bytes(&ascii_orient), iw3_array_bytes(&encoded), 16, 16, &ascii_carried);
	iw3_array ascii_segments;
	iw3_array_init(&ascii_segments, sizeof(iw3_test_jpeg_segment));
	iw3_test_header_segments(iw3_array_bytes(&ascii_carried), &ascii_segments);

	iw3_check(t,
	          bad_segments.count > 0 && find_segment(&bad_segments, 0xE1, "Exif\0\0", 6) == NULL &&
	              count_marker(&bad_segments, 0xFE) > 0 && ascii_segments.count > 0 &&
	              find_segment(&ascii_segments, 0xE1, "Exif\0\0", 6) == NULL,
	          "EXIF that cannot be corrected is dropped rather than left claiming the old orientation");
	iw3_test_header_segments_free(&ascii_segments);
	iw3_array_free(&ascii_carried);
	iw3_test_header_segments_free(&bad_segments);
	iw3_array_free(&bad_carried);
	iw3_array_free(&tmp_exif);
	iw3_array_free(&ascii_orient);
	iw3_array_free(&bad_exif);

	iw3_array scratch_out;
	iw3_array_init(&scratch_out, sizeof(uint8_t));
	const uint8_t png_sig[4] = {0x89, 'P', 'N', 'G'};
	const dd_view_u8 src_view = iw3_array_bytes(&source);
	const dd_view_u8 enc_view = iw3_array_bytes(&encoded);
	const bool trunc_empty = !carry_metadata(dd_view_of(src_view.p, 40), enc_view, 16, 16, &scratch_out);
	const bool noscan_empty = !carry_metadata(src_view, dd_view_of(enc_view.p, 20), 16, 16, &scratch_out);
	const bool png_empty = !carry_metadata(dd_view_of(png_sig, 4), enc_view, 16, 16, &scratch_out);
	const bool zero_empty = !carry_metadata(src_view, enc_view, 0, 16, &scratch_out);
	iw3_check(t, trunc_empty && noscan_empty && png_empty && zero_empty,
	          "truncated, scanless and non-JPEG inputs carry nothing");

	snprintf(storage->missing, sizeof storage->missing, "%.*s/missing.jpg", (int)root.len, (const char*)root.p);
	iw3_array missing_bytes;
	iw3_array_init(&missing_bytes, sizeof(uint8_t));
	(void)iw3_test_read_bytes(iw3_cs(storage->missing), &missing_bytes);
	const bool plain_hdr_ok = header_of(iw3_array_bytes(&encoded), &scratch_out) && scratch_out.count > 2;
	const bool missing_hdr_empty = !header_of(iw3_array_bytes(&missing_bytes), &scratch_out);
	iw3_check(t, plain_hdr_ok && missing_hdr_empty,
	          "header reading stops at the first scan and fails cleanly for a missing file");
	iw3_array_free(&missing_bytes);
	iw3_array_free(&scratch_out);
	iw3_array_free(&carried);
	iw3_array_free(&exif_le);
	iw3_array_free(&seg_buf);
	iw3_array_free(&source);
	iw3_array_free(&encoded);

	if (!iw3_test_photo_writer_available())
	{
		iw3_skip(t, "Metadata carried from camera photos: the fixture photos are written through Windows Imaging Component.");
		iw3_image_release(square);
		if (local_hist != NULL)
		{
			(void)iw3_undo_set_history(prev_hist);
			iw3_undo_history_destroy(local_hist);
		}
		remove_tree(root);
		dd_free(t->alloc, storage, sizeof *storage);
		return;
	}

	uint8_t srgb_buf[512];
	const dd_string srgb =
		iw3_test_system_profile("sRGB Color Space Profile.icm", dd_slice_of(srgb_buf, sizeof srgb_buf));
	iw3_image* halves = iw3_image_create(DD_PIXEL_BGRA8, 32, 16);
	for (int32_t y = 0; y < 16; ++y)
	{
		for (int32_t x = 0; x < 32; ++x)
		{
			((uint32_t*)halves->pixels.pixels)[(size_t)y * 32 + (size_t)x] =
				x < 16 ? UINT32_C(0xffff0000) : UINT32_C(0xff0000ff);
		}
	}
	iw3_test_photo camera_photo;
	memset(&camera_photo, 0, sizeof camera_photo);
	camera_photo.container = IW3_TEST_CONTAINER_JPEG;
	camera_photo.orientation = 6;
	camera_photo.camera = true;
	camera_photo.profile = srgb;

	snprintf(storage->sideways, sizeof storage->sideways, "%.*s/sideways.jpg", (int)root.len, (const char*)root.p);
	const dd_string sideways = iw3_cs(storage->sideways);
	iw3_check(t, iw3_test_write_photo(sideways, halves, &camera_photo),
	          "a camera JPEG with full metadata can be written");

	char note_hex_buf[64];
	const dd_string expected_note = iw3_test_hex(iw3_test_maker_note(), dd_slice_of(note_hex_buf, sizeof note_hex_buf));

	iw3_image* upright_img = iw3_load_image(sideways);
	iw3_file_encode_params everything = iw3_file_encode_params_default();
	everything.metadata_source = sideways;
	everything.carry = IW3_CARRY_ALL;

	snprintf(storage->copy, sizeof storage->copy, "%.*s/sideways-copy.jpg", (int)root.len, (const char*)root.p);
	const dd_string copy = iw3_cs(storage->copy);
	iw3_check(t,
	          upright_img != NULL && upright_img->pixels.width == 16 &&
	              iw3_save_image(upright_img, copy, IW3_SAVE_JPEG, &everything, true, NULL, NULL, NULL,
	                             dd_slice_u8_make(NULL, 0)),
	          "an upright photo is saved with its source's metadata");
	iw3_image* copy_loaded = iw3_load_image(copy);
	char prop_buf[256];
	const dd_string xmp_orient =
		iw3_test_property_text(copy, "/xmp/tiff:Orientation", dd_slice_of(prop_buf, sizeof prop_buf));
	iw3_check(t,
	          iw3_read_orientation(copy) == DD_ORIENTATION_TOP_LEFT && copy_loaded != NULL &&
	              copy_loaded->pixels.height == 32 && dd_string_eq(xmp_orient, iw3_cs("1")),
	          "the saved JPEG is upright in its pixels and in its EXIF and XMP orientation");
	iw3_image_release(copy_loaded);

	const dd_string exif_w =
		iw3_test_property_text(copy, "/app1/ifd/exif/{ushort=40962}", dd_slice_of(prop_buf, sizeof prop_buf));
	char prop_buf2[256];
	const dd_string exif_h =
		iw3_test_property_text(copy, "/app1/ifd/exif/{ushort=40963}", dd_slice_of(prop_buf2, sizeof prop_buf2));
	iw3_check(t,
	          keeps_camera_props(copy, expected_note) && upright_rgb_profile(copy, srgb) &&
	              dd_string_eq(exif_w, iw3_cs("16")) && dd_string_eq(exif_h, iw3_cs("32")),
	          "camera, date, GPS, the maker note byte for byte, the colour profile and the new size are carried");

	iw3_file_encode_params appearance = everything;
	appearance.carry = IW3_CARRY_COLOR_PROFILE_ONLY;
	snprintf(storage->conv_png, sizeof storage->conv_png, "%.*s/converted.png", (int)root.len, (const char*)root.p);
	snprintf(storage->conv_jpg, sizeof storage->conv_jpg, "%.*s/converted.jpg", (int)root.len, (const char*)root.p);
	const dd_string converted = iw3_cs(storage->conv_png);
	const dd_string converted_jpeg = iw3_cs(storage->conv_jpg);
	const iw3_item_metadata conv_md = iw3_read_metadata(converted_jpeg);
	iw3_check(t,
	          iw3_save_image(upright_img, converted, IW3_SAVE_PNG, &appearance, true, NULL, NULL, NULL,
	                         dd_slice_u8_make(NULL, 0)) &&
	              iw3_save_image(upright_img, converted_jpeg, IW3_SAVE_JPEG, &appearance, true, NULL, NULL, NULL,
	                             dd_slice_u8_make(NULL, 0)) &&
	              upright_rgb_profile(converted, srgb) && upright_rgb_profile(converted_jpeg, srgb) &&
	              conv_md.camera.len == 0 && iw3_read_orientation(converted_jpeg) == DD_ORIENTATION_TOP_LEFT,
	          "carrying the profile alone keeps colour and writes no camera data or orientation");

	iw3_file_encode_params missing_params = everything;
	snprintf(storage->vanished, sizeof storage->vanished, "%.*s/vanished.jpg", (int)root.len, (const char*)root.p);
	missing_params.metadata_source = iw3_cs(storage->vanished);
	snprintf(storage->unsourced, sizeof storage->unsourced, "%.*s/unsourced.jpg", (int)root.len, (const char*)root.p);
	snprintf(storage->bitmap, sizeof storage->bitmap, "%.*s/profile.bmp", (int)root.len, (const char*)root.p);
	const dd_string unsourced = iw3_cs(storage->unsourced);
	const dd_string bitmap = iw3_cs(storage->bitmap);
	iw3_image* unsourced_img = NULL;
	iw3_image* bitmap_img = NULL;
	const bool unsourced_ok = iw3_save_image(upright_img, unsourced, IW3_SAVE_JPEG, &missing_params, true, NULL, NULL,
	                                         NULL, dd_slice_u8_make(NULL, 0));
	if (unsourced_ok)
	{
		unsourced_img = iw3_load_image(unsourced);
	}
	const bool bitmap_ok = iw3_save_image(upright_img, bitmap, IW3_SAVE_BMP, &everything, true, NULL, NULL, NULL,
	                                      dd_slice_u8_make(NULL, 0));
	if (bitmap_ok)
	{
		bitmap_img = iw3_load_image(bitmap);
	}
	iw3_check(t,
	          unsourced_ok && unsourced_img != NULL && unsourced_img->pixels.height == 32 && bitmap_ok &&
	              bitmap_img != NULL && bitmap_img->pixels.height == 32,
	          "an unreadable source or a format without metadata still saves the pixels");
	iw3_image_release(unsourced_img);
	iw3_image_release(bitmap_img);
	iw3_image_release(upright_img);

	snprintf(storage->tiff, sizeof storage->tiff, "%.*s/scan.tif", (int)root.len, (const char*)root.p);
	const dd_string tiff = iw3_cs(storage->tiff);
	uint8_t rswop_buf[512];
	iw3_test_photo scan;
	memset(&scan, 0, sizeof scan);
	scan.container = IW3_TEST_CONTAINER_TIFF;
	scan.orientation = 8;
	scan.camera = true;
	scan.profile = iw3_test_system_profile("RSWOP.icm", dd_slice_of(rswop_buf, sizeof rswop_buf));
	const bool cmyk = scan.profile.len > 0;
	scan.cmyk = cmyk;
	if (!cmyk)
	{
		scan.profile = srgb;
	}
	iw3_check(t, iw3_test_write_photo(tiff, halves, &scan),
	          "a TIFF with orientation, camera fields and a profile is written");
	const iw3_item_metadata tiff_md = iw3_read_metadata(tiff);
	iw3_check(t,
	          dd_string_eq(tiff_md.camera, iw3_cs("TestCam QA-9000")) &&
	              dd_string_eq(tiff_md.date_taken, iw3_cs("2025:07:14 10:20:30")),
	          "a TIFF's camera and capture date are read, as a JPEG's are");

	snprintf(storage->tiff_copy, sizeof storage->tiff_copy, "%.*s/scan-copy.tif", (int)root.len, (const char*)root.p);
	const dd_string tiff_copy = iw3_cs(storage->tiff_copy);
	iw3_image* turned_tiff = iw3_load_image(tiff);
	everything.metadata_source = tiff;
	const bool tiff_saved = turned_tiff != NULL && turned_tiff->pixels.height == 32 &&
	                        iw3_save_image(turned_tiff, tiff_copy, IW3_SAVE_TIFF, &everything, true, NULL, NULL, NULL,
	                                       dd_slice_u8_make(NULL, 0));
	iw3_image* tiff_copy_img = tiff_saved ? iw3_load_image(tiff_copy) : NULL;
	const dd_string tiff_make =
		iw3_test_property_text(tiff_copy, "/ifd/{ushort=271}", dd_slice_of(prop_buf, sizeof prop_buf));
	const dd_string tiff_xmp_o =
		iw3_test_property_text(tiff_copy, "/ifd/xmp/tiff:Orientation", dd_slice_of(prop_buf2, sizeof prop_buf2));
	iw3_check(t,
	          tiff_saved && tiff_copy_img != NULL &&
	              pixels_eq(tiff_copy_img, image_pixels(turned_tiff), image_pixel_count(turned_tiff)) &&
	              iw3_read_orientation(tiff_copy) == DD_ORIENTATION_TOP_LEFT &&
	              dd_string_eq(tiff_make, iw3_cs("TestCam")) && dd_string_eq(tiff_xmp_o, iw3_cs("1")),
	          "a TIFF saved into TIFF keeps its metadata, with the orientation reset in EXIF and XMP");
	iw3_image_release(tiff_copy_img);
	iw3_image_release(turned_tiff);

	bool cmyk_profile_ok = false;
	if (cmyk)
	{
		iw3_array spaces;
		iw3_array_init(&spaces, sizeof(dd_string));
		iw3_test_profile_spaces(tiff_copy, &spaces);
		cmyk_profile_ok = spaces.count == 0;
		iw3_array_free(&spaces);
	}
	else
	{
		cmyk_profile_ok = upright_rgb_profile(tiff_copy, srgb);
	}
	iw3_check(t, cmyk_profile_ok, "a TIFF's RGB profile is kept and a CMYK one is removed from the RGB output");

	snprintf(storage->png, sizeof storage->png, "%.*s/screenshot.png", (int)root.len, (const char*)root.p);
	snprintf(storage->png_copy, sizeof storage->png_copy, "%.*s/screenshot-copy.png", (int)root.len, (const char*)root.p);
	const dd_string png = iw3_cs(storage->png);
	const dd_string png_copy = iw3_cs(storage->png_copy);
	iw3_test_photo screen;
	memset(&screen, 0, sizeof screen);
	screen.container = IW3_TEST_CONTAINER_PNG;
	screen.profile = srgb;
	screen.png_text = "Tester";
	everything.metadata_source = png;
	const bool png_saved = iw3_test_write_photo(png, square, &screen) &&
	                       iw3_save_image(square, png_copy, IW3_SAVE_PNG, &everything, true, NULL, NULL, NULL,
	                                      dd_slice_u8_make(NULL, 0));
	const dd_string png_author =
		iw3_test_property_text(png_copy, "/tEXt/{str=Author}", dd_slice_of(prop_buf, sizeof prop_buf));
	iw3_check(t, png_saved && dd_string_eq(png_author, iw3_cs("Tester")) && upright_rgb_profile(png_copy, srgb),
	          "a PNG saved into PNG keeps its text and colour profile");

	iw3_image* wide_png = iw3_image_create(DD_PIXEL_RGBX16, 8, 6);
	if (wide_png != NULL)
	{
		for (int32_t y = 0; y < 6; ++y)
		{
			uint16_t* row = (uint16_t*)(wide_png->pixels.pixels + (ptrdiff_t)y * wide_png->pixels.stride);
			for (int32_t x = 0; x < 8; ++x)
			{
				row[(size_t)x * 4u] = (uint16_t)(12000 + x * 4000);
				row[(size_t)x * 4u + 1u] = (uint16_t)(18000 + y * 3000);
				row[(size_t)x * 4u + 2u] = (uint16_t)(24000 + x * 2000);
				row[(size_t)x * 4u + 3u] = 0;
			}
		}
	}
	char wide_png_path[IW3_PATH_CAP];
	snprintf(wide_png_path, sizeof wide_png_path, "%.*s/screenshot-wide-copy.png", (int)root.len,
	         (const char*)root.p);
	const dd_string wide_png_copy = iw3_cs(wide_png_path);
	const bool wide_png_saved =
		wide_png != NULL && iw3_save_image(wide_png, wide_png_copy, IW3_SAVE_PNG, &everything, true, NULL, NULL,
		                                   NULL, dd_slice_u8_make(NULL, 0));
	iw3_picture_signal wide_signal;
	iw3_picture_signal_init(&wide_signal);
	iw3_image* wide_png_loaded = wide_png_saved ? iw3_load_image_for_edit(wide_png_copy, &wide_signal) : NULL;
	const dd_string wide_png_author =
		iw3_test_property_text(wide_png_copy, "/tEXt/{str=Author}", dd_slice_of(prop_buf, sizeof prop_buf));
	iw3_check(t,
	          wide_png_loaded != NULL && !wide_signal.narrowed &&
	              draw_pixel_is_wide(wide_png_loaded->pixels.format) &&
	              upright_rgb_profile(wide_png_copy, srgb) &&
	              dd_string_eq(wide_png_author, iw3_cs("Tester")),
	          "a wide PNG uses the high-depth encoder while still carrying text metadata and its profile");
	iw3_picture_signal_free(&wide_signal);
	iw3_image_release(wide_png_loaded);
	iw3_image_release(wide_png);

	snprintf(storage->edited, sizeof storage->edited, "%.*s/edited.jpg", (int)root.len, (const char*)root.p);
	const dd_string edited = iw3_cs(storage->edited);
	iw3_check(t, iw3_test_write_photo(edited, halves, &camera_photo), "the Photo Edit fixture can be written");
	iw3_image* edit_preview = iw3_load_image_for_area(edited, 1024, 1024);
	iw3_edit_view_prepare_for_tests(edited, edit_preview);
	const bool edit_saved = iw3_edit_view_save_to(edited, true);
	iw3_check(t, edit_saved, "an in-place Photo Edit save succeeds");
	iw3_image_release(edit_preview);
	iw3_edit_view_reset();

	iw3_image* edited_loaded = iw3_load_image(edited);
	iw3_check(t,
	          iw3_read_orientation(edited) == DD_ORIENTATION_TOP_LEFT && edited_loaded != NULL &&
	              edited_loaded->pixels.height == 32 && keeps_camera_props(edited, expected_note) &&
	              upright_rgb_profile(edited, srgb),
	          "Photo Edit's in-place save writes upright pixels and keeps the photo's metadata and profile");
	iw3_image_release(edited_loaded);

	snprintf(storage->backup, sizeof storage->backup, "%.*s/edited-original.jpg", (int)root.len, (const char*)root.p);
	const dd_string backup = iw3_cs(storage->backup);
	iw3_image* backup_loaded = iw3_load_image(backup);
	iw3_check(t,
	          iw3_read_orientation(backup) == DD_ORIENTATION_RIGHT_TOP && backup_loaded != NULL &&
	              backup_loaded->pixels.height == 32 && keeps_camera_props(backup, expected_note),
	          "the original backup is the untouched photo");
	iw3_image_release(backup_loaded);

	iw3_convert_settings* conv_settings =
	    (iw3_convert_settings*)dd_alloc(t->alloc, sizeof(iw3_convert_settings));
	if (conv_settings != NULL)
	{
		memset(conv_settings, 0, sizeof *conv_settings);
		conv_settings->format = IW3_SAVE_PNG;
		conv_settings->quality = 90;
		snprintf(conv_settings->destination, sizeof conv_settings->destination, "%.*s/converted", (int)root.len,
		         (const char*)root.p);
		iw3_task_plan* const plan = &storage->plan;
		iw3_task_plan_init(plan);
		const dd_view_string targets = {&sideways, 1};
		iw3_convert_analyze(targets, conv_settings, plan);
		char review_buf[IW3_LINE_CAP];
		dd_string review = iw3_string_empty();
		if (plan->rows.count > 0)
		{
			const iw3_task_row* r0 = (const iw3_task_row*)iw3_array_at(&plan->rows, 0);
			iw3_convert_row crow;
			memset(&crow, 0, sizeof crow);
			crow.source = r0->source;
			crow.destination = r0->destination;
			(void)iw3_read_dimensions(r0->source, &crow.width, &crow.height);
			review = iw3_convert_describe_changes(&crow, conv_settings, dd_slice_of(review_buf, sizeof review_buf));
		}
		const iw3_task_run_options run_opts = iw3_convert_run_options(conv_settings, targets);
		iw3_cancel cancel = {0};
		iw3_run_plan(plan, &cancel, 0, &run_opts);
		const dd_string output =
		    plan->rows.count > 0 ? ((const iw3_task_row*)iw3_array_at(&plan->rows, 0))->destination : iw3_string_empty();
		iw3_image* result = output.len > 0 ? iw3_load_image(output) : NULL;
		const char* row_change =
		    plan->rows.count > 0 ? ((const iw3_task_row*)iw3_array_at(&plan->rows, 0))->change : "";
		iw3_check(t,
		          bytes_starts_with(dd_view_u8_make(review.p, review.len), "16 x 32", 7) &&
		              iw3_task_plan_count(plan, IW3_ROW_SUCCESS) == 1 && result != NULL &&
		              result->pixels.width == 16 && result->pixels.height == 32 && strcmp(row_change, "16 x 32") == 0,
		          "Convert reviews and writes the upright size");
		const iw3_item_metadata out_md = output.len > 0 ? iw3_read_metadata(output) : (iw3_item_metadata){0};
		iw3_check(t,
		          output.len > 0 && iw3_read_orientation(output) == DD_ORIENTATION_TOP_LEFT && out_md.camera.len == 0 &&
		              upright_rgb_profile(output, srgb),
		          "Convert writes upright pixels with the colour profile but no camera data");
		iw3_image_release(result);
		iw3_task_plan_free(plan);
		iw3_convert_run_options_free_for_test();
		dd_free(t->alloc, conv_settings, sizeof(iw3_convert_settings));
	}

	iw3_image_release(halves);
	iw3_image_release(square);
	if (local_hist != NULL)
	{
		(void)iw3_undo_set_history(prev_hist);
		iw3_undo_history_destroy(local_hist);
	}
	remove_tree(root);
	dd_free(t->alloc, storage, sizeof *storage);
}
