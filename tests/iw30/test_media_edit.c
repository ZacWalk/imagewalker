// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Regression coverage of Photo Edit geometry, document detection, and bundled WebP (TestPhotoGeometry.h).

#include "test.h"

#include "files.h"
#include "iw3_base.h"
#include "libdesktop/sys/file.h"
#include "libdesktop/sys/listing.h"
#include "libdesktop/sys/path.h"
#include "libdesktop/sys/transfer.h"
#include "libdesktop/ui/event.h"
#include "libfiles/encode.h"
#include "libfiles/scan.h"
#include "media_edit.h"
#include "test_fixtures.h"
#include "view_edit.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint32_t* me_pixels(const iw3_image* img)
{
	return (const uint32_t*)img->pixels.pixels;
}

static size_t me_pixel_count(const iw3_image* img)
{
	return (size_t)img->pixels.width * (size_t)img->pixels.height;
}

static bool me_images_eq(const iw3_image* a, const iw3_image* b)
{
	if (a == NULL || b == NULL)
	{
		return false;
	}
	if (a->pixels.width != b->pixels.width || a->pixels.height != b->pixels.height)
	{
		return false;
	}
	return memcmp(a->pixels.pixels, b->pixels.pixels, me_pixel_count(a) * sizeof(uint32_t)) == 0;
}

static void me_remove_tree(dd_string path)
{
	dd_arena scratch;
	dd_arena_init_growable(&scratch, iw3_alloc(), 4096);
	const dd_view_string paths = {&path, 1};
	sys_transfer_result res = {0};
	(void)sys_delete_items(paths, SYS_DELETE_PERMANENT, NULL, &scratch, &res, NULL);
	dd_arena_free(&scratch);
}

static bool refuse_commit(void* ctx)
{
	(void)ctx;
	return false;
}

static bool race_commit(void* ctx)
{
	const dd_string* race_path = (const dd_string*)ctx;
	const uint8_t data[] = {'r', 'a', 'c', 'i', 'n', 'g', ' ', 'o', 'u', 't', 'p', 'u', 't'};
	(void)iw3_test_write_bytes(*race_path, dd_view_of(data, sizeof data));
	return true;
}

static bool webp_encode(const iw3_image* image, int32_t quality, bool lossless, iw3_array* out)
{
	iw3_array_clear(out);
	if (image == NULL || image->pixels.pixels == NULL || image->pixels.width <= 0 || image->pixels.height <= 0)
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
	lf_webp_options opts = lf_webp_options_default();
	opts.quality = quality;
	opts.lossless = lossless;
	opts.exact = true;
	const dd_image_view view = iw3_image_view(image);
	const dd_status s = lf_encode_webp(&view, NULL, &opts, iw3_alloc(), &scratch, &writer, NULL, NULL);
	bool ok = false;
	if (s == DD_OK)
	{
		ok = iw3_array_append(out, dd_memory_file_bytes(&mf)) == DD_OK;
	}
	dd_arena_free(&scratch);
	dd_arena_free(&mf_arena);
	return ok;
}

static bool webp_probe(dd_view_u8 encoded, int32_t* width, int32_t* height)
{
	if (encoded.len == 0)
	{
		return false;
	}
	dd_memory_file mf;
	dd_memory_file_fixed(&mf, dd_slice_u8_make((uint8_t*)(uintptr_t)encoded.p, encoded.len), encoded.len);
	const dd_file_reader reader = dd_memory_file_reader(&mf);
	lf_webp_header hdr;
	memset(&hdr, 0, sizeof hdr);
	if (!lf_probe_webp_header(&reader, &hdr))
	{
		return false;
	}
	*width = hdr.width;
	*height = hdr.height;
	return true;
}

void iw3_test_photo_geometry(dd_test* t)
{
	iw3_section(t, "Photo Edit inverse homography, alpha, crop handles and draft undo");

	iw3_image* image = iw3_image_create(DD_PIXEL_BGRA8, 101, 101);
	for (int32_t y = 0; y < 101; ++y)
	{
		for (int32_t x = 0; x < 101; ++x)
		{
			((uint32_t*)image->pixels.pixels)[(size_t)y * 101 + (size_t)x] =
				UINT32_C(0xff000000) | (uint32_t)(x * 2) | ((uint32_t)(y * 2) << 16);
		}
	}
	((uint32_t*)image->pixels.pixels)[0] = UINT32_C(0x00123456);

	iw3_image* identity = iw3_correct_perspective(image, iw3_quad_whole_picture);
	iw3_check(t, me_images_eq(identity, image),
	          "identity perspective preserves every bit, including RGB under zero alpha");
	iw3_image_release(identity);

	const iw3_quad trapezoid = {{{0.25, 0.0}, {0.75, 0.0}, {1.0, 1.0}, {0.0, 1.0}}};
	iw3_image* corrected = iw3_correct_perspective(image, trapezoid);
	iw3_check(t, corrected != NULL && corrected->pixels.width == 101 && corrected->pixels.height == 104,
	          "a trapezoid's longest opposing edges establish a bounded output resolution");
	if (corrected != NULL && corrected->pixels.width > 0 && corrected->pixels.height > 0)
	{
		const uint32_t* cp = me_pixels(corrected);
		const uint32_t* ip = me_pixels(image);
		const size_t cn = me_pixel_count(corrected);
		const size_t in = me_pixel_count(image);
		iw3_check(t,
		          cp[0] == ip[25] && cp[100] == ip[75] && cp[cn - 101] == ip[101 * 100] && cp[cn - 1] == ip[in - 1],
		          "all four output corners inverse-map to their reviewed source corners");
		const int32_t y = corrected->pixels.height / 2;
		const double v = (double)y / (double)(corrected->pixels.height - 1);
		const int32_t expected_red = (int32_t)llround(200.0 * v / (2.0 - v));
		const uint32_t pixel = cp[(size_t)y * (size_t)corrected->pixels.width + 50];
		const int32_t actual_red = (int32_t)((pixel >> 16) & 255u);
		const int32_t actual_blue = (int32_t)(pixel & 255u);
		iw3_check(t, abs(actual_red - expected_red) <= 1 && abs(actual_blue - 100) <= 1,
		          "interior samples use the projective denominator, not affine or bilinear corner interpolation");
	}
	iw3_image_release(corrected);

	const iw3_quad invalids[5] = {
		{{{0.0, 0.0}, {1.0, 1.0}, {1.0, 0.0}, {0.0, 1.0}}},
		{{{0.0, 0.0}, {0.0, 0.0}, {1.0, 1.0}, {0.0, 1.0}}},
		{{{-0.01, 0.0}, {1.0, 0.0}, {1.0, 1.0}, {0.0, 1.0}}},
		{{{0.0, 0.0}, {1.0, 0.0}, {0.1, 0.1}, {0.0, 1.0}}},
		{{{NAN, 0.0}, {1.0, 0.0}, {1.0, 1.0}, {0.0, 1.0}}},
	};
	for (size_t i = 0; i < 5; ++i)
	{
		iw3_image* bad = iw3_correct_perspective(image, invalids[i]);
		iw3_check(t, !iw3_quad_valid(invalids[i]) && bad == NULL,
		          "crossed, degenerate, out-of-bounds, concave and non-finite quadrilaterals are refused");
		iw3_image_release(bad);
	}

	iw3_image malformed = *image;
	malformed.pixels.stride = 4;
	iw3_image* bad_src = iw3_correct_perspective(&malformed, trapezoid);
	iw3_check(t, bad_src == NULL, "perspective validates the source buffer before sampling");
	iw3_image_release(bad_src);

	const iw3_quad amplified = {{{0.49, 0.0}, {0.51, 0.0}, {1.0, 1.0}, {0.0, 1.0}}};
	iw3_check(t, iw3_perspective_size((ld_size){100000, 500}, amplified).width == 0,
	          "panoramic perspective amplification is rejected before a multi-gigabyte allocation");

	iw3_image* thin = iw3_image_create(DD_PIXEL_BGRA8, 10000, 2);
	for (size_t i = 0; i < 20000; ++i)
	{
		((uint32_t*)thin->pixels.pixels)[i] = UINT32_C(0xffabcdef);
	}
	iw3_image* thin_out = iw3_correct_perspective(thin, amplified);
	iw3_check(t, thin_out == NULL, "rendering obeys the same bounded geometry decision as preview and drag validation");
	iw3_image_release(thin_out);
	iw3_image_release(thin);

	iw3_image* alpha = iw3_image_create(DD_PIXEL_BGRA8, 101, 101);
	for (int32_t y = 0; y < 101; ++y)
	{
		for (int32_t x = 0; x < 101; ++x)
		{
			((uint32_t*)alpha->pixels.pixels)[(size_t)y * 101 + (size_t)x] =
				x < 50 ? UINT32_C(0x800000ff) : UINT32_C(0x00ff0000);
		}
	}
	iw3_image* sampled = iw3_correct_perspective(alpha, trapezoid);
	bool alpha_ok = sampled != NULL && me_pixel_count(sampled) > 0;
	if (alpha_ok)
	{
		const uint32_t* sp = me_pixels(sampled);
		const size_t sn = me_pixel_count(sampled);
		for (size_t i = 0; i < sn; ++i)
		{
			const uint32_t p = sp[i];
			if ((p >> 24) > 128 || ((p >> 24) != 0 && (p & UINT32_C(0x00ffffff)) != UINT32_C(0x000000ff)))
			{
				alpha_ok = false;
				break;
			}
		}
	}
	iw3_check(t, alpha_ok, "projective interpolation preserves translucency without bleeding invisible colour");
	iw3_image_release(sampled);
	iw3_image_release(alpha);

	iw3_image_edits stack;
	iw3_image_edits_init(&stack);
	stack.has_perspective = true;
	stack.perspective = trapezoid;
	stack.rotation = 1;
	stack.crop = (ld_rect){10, 20, 60, 80};
	stack.brightness = 20;
	iw3_image* saved = iw3_apply_image_edits(image, &stack, true, NULL, iw3_bytes_empty());

	iw3_image_edits geometry_only = stack;
	geometry_only.crop = (ld_rect){0, 0, 0, 0};
	iw3_image_edits_reset_color(&geometry_only);
	iw3_image* frame =
		iw3_apply_image_edits(image, &geometry_only, false, NULL, iw3_bytes_empty());

	iw3_image_edits tail;
	iw3_image_edits_init(&tail);
	tail.crop = stack.crop;
	tail.brightness = stack.brightness;
	iw3_image* expected = iw3_apply_image_edits(frame, &tail, true, NULL, iw3_bytes_empty());
	iw3_check(t, saved != NULL && saved->pixels.width == 50 && saved->pixels.height == 60 && me_images_eq(saved, expected),
	          "the stack consistently applies perspective, quarter turns, crop, then colour");

	iw3_preview_source preview;
	iw3_preview_source_init(&preview);
	iw3_preview_source_update(&preview, image, (ld_size){51, 51});
	const iw3_image_edits scaled = iw3_scaled_edits(
		&stack, (ld_size){101, 101}, (ld_size){preview.image->pixels.width, preview.image->pixels.height});
	iw3_image* preview_result =
		iw3_apply_image_edits(preview.image, &scaled, true, NULL, iw3_bytes_empty());
	iw3_check(t,
	          scaled.has_perspective && iw3_quad_eq(scaled.perspective, stack.perspective) && preview_result != NULL &&
	              preview_result->pixels.width > 0 &&
	              abs(preview_result->pixels.width * 2 - saved->pixels.width) <= 2 &&
	              abs(preview_result->pixels.height * 2 - saved->pixels.height) <= 2,
	          "preview and save share normalized perspective corners and full-resolution crop geometry");
	iw3_image_release(preview_result);
	iw3_preview_source_free(&preview);
	iw3_image_release(expected);
	iw3_image_release(frame);
	iw3_image_release(saved);

	const ld_rect bounds = {10, 20, 110, 100};
	const ld_rect crop = {30, 40, 70, 70};
	iw3_check(t,
	          iw3_crop_handle_at(crop, (ld_point){30, 40}, 4) == IW3_CROP_HANDLE_TOP_LEFT &&
	              iw3_crop_handle_at(crop, (ld_point){70, 70}, 4) == IW3_CROP_HANDLE_BOTTOM_RIGHT &&
	              iw3_crop_handle_at(crop, (ld_point){50, 55}, 4) == IW3_CROP_HANDLE_MOVE,
	          "crop hit testing distinguishes corners and an interior move");

	static const iw3_crop_handle handles[9] = {
		IW3_CROP_HANDLE_MOVE,   IW3_CROP_HANDLE_LEFT,      IW3_CROP_HANDLE_RIGHT,
		IW3_CROP_HANDLE_TOP,    IW3_CROP_HANDLE_BOTTOM,    IW3_CROP_HANDLE_TOP_LEFT,
		IW3_CROP_HANDLE_TOP_RIGHT, IW3_CROP_HANDLE_BOTTOM_LEFT, IW3_CROP_HANDLE_BOTTOM_RIGHT,
	};
	static const ld_point deltas[3] = {{-10000, -10000}, {10000, 10000}, {INT_MAX, INT_MIN}};
	for (size_t hi = 0; hi < 9; ++hi)
	{
		for (size_t di = 0; di < 3; ++di)
		{
			const ld_rect dragged = iw3_drag_crop(crop, bounds, handles[hi], deltas[di]);
			iw3_check(t,
			          dragged.right - dragged.left >= 1 && dragged.bottom - dragged.top >= 1 &&
			              dragged.left >= bounds.left && dragged.top >= bounds.top &&
			              dragged.right <= bounds.right && dragged.bottom <= bounds.bottom,
			          "every crop handle and move clamps at the source bounds without inverting or overflowing");
		}
	}

	iw3_edit_history history;
	iw3_edit_history_init(&history);
	const iw3_image_edits original = stack;
	stack.crop.left += 2;
	stack.crop.right += 2;
	iw3_edit_history_record(&history, &original, &stack, 0);
	const iw3_image_edits before = stack;
	stack.has_perspective = true;
	stack.perspective = iw3_quad_whole_picture;
	iw3_edit_history_record(&history, &before, &stack, 0);
	iw3_check(t,
	          iw3_edit_history_undo(&history, &stack) && iw3_image_edits_eq(&stack, &before) &&
	              iw3_edit_history_undo(&history, &stack) && iw3_image_edits_eq(&stack, &original) &&
	              iw3_edit_history_redo(&history, &stack) && iw3_image_edits_eq(&stack, &before),
	          "undo and redo preserve entire independent geometry/colour stack snapshots");
	iw3_image_edits changed = stack;
	changed.tint = 12;
	iw3_edit_history_record(&history, &stack, &changed, 0);
	iw3_check(t, !iw3_edit_history_can_redo(&history), "a new edit discards the obsolete redo branch");
	iw3_edit_history_clear(&history);
	iw3_check(t, !iw3_edit_history_can_undo(&history) && !iw3_edit_history_can_redo(&history),
	          "a saved baseline clears draft-only undo history");
	iw3_edit_history_free(&history);

	iw3_image* ui_image = iw3_image_create(DD_PIXEL_BGRA8, 2000, 1600);
	for (size_t i = 0; i < 2000u * 1600u; ++i)
	{
		((uint32_t*)ui_image->pixels.pixels)[i] = UINT32_C(0xffeeeeee);
	}
	iw3_edit_view_reset();
	iw3_edit_view_prepare_for_tests(iw3_cs("geometry.png"), ui_image);
	iw3_edit_view_mouse_for_tests(UI_IN_POINTER_DOWN, (ld_point){210, 170}, false);
	iw3_edit_view_mouse_for_tests(UI_IN_POINTER_UP, (ld_point){210, 170}, false);
	iw3_check(t, iw3_image_edits_is_empty(iw3_edit_view_photo_edits()) && !iw3_edit_view_can_undo(),
	          "clicking a crop handle without moving does not dirty the draft or create undo history");

	iw3_edit_view_mouse_for_tests(UI_IN_POINTER_DOWN, (ld_point){210, 170}, false);
	iw3_edit_view_mouse_for_tests(UI_IN_POINTER_MOVE, (ld_point){160, 130}, true);
	iw3_edit_view_mouse_for_tests(UI_IN_POINTER_MOVE, (ld_point){110, 90}, true);
	iw3_edit_view_mouse_for_tests(UI_IN_POINTER_UP, (ld_point){110, 90}, false);
	const ld_rect draft_crop = iw3_edit_view_photo_edits()->crop;
	iw3_check(t,
	          draft_crop.left == 0 && draft_crop.top == 0 && draft_crop.right == 1000 && draft_crop.bottom == 800 &&
	              !iw3_edit_view_dragging_for_tests(),
	          "interactive crop drags convert preview distance into full-resolution pixels");
	iw3_edit_view_undo();
	iw3_check(t, iw3_image_edits_is_empty(iw3_edit_view_photo_edits()) && !iw3_edit_view_can_undo(),
	          "a complete drag is exactly one undo step, not one step per mouse move");
	iw3_edit_view_redo();
	const iw3_image_edits reviewed = *iw3_edit_view_photo_edits();
	iw3_edit_view_mouse_for_tests(UI_IN_POINTER_DOWN, (ld_point){110, 90}, false);
	iw3_edit_view_mouse_for_tests(UI_IN_POINTER_MOVE, (ld_point){50, 50}, true);
	iw3_edit_view_cancel_for_tests();
	iw3_check(t, iw3_image_edits_eq(iw3_edit_view_photo_edits(), &reviewed) && !iw3_edit_view_dragging_for_tests(),
	          "Escape cancels a drag without losing the prior reviewed crop");

	iw3_edit_view_corners_for_tests();
	iw3_edit_view_mouse_for_tests(UI_IN_POINTER_DOWN, (ld_point){10, 10}, false);
	iw3_edit_view_mouse_for_tests(UI_IN_POINTER_MOVE, (ld_point){30, 30}, true);
	iw3_edit_view_mouse_for_tests(UI_IN_POINTER_UP, (ld_point){30, 30}, false);
	iw3_check(t,
	          iw3_edit_view_photo_edits()->has_perspective && !iw3_image_edits_has_crop(iw3_edit_view_photo_edits()),
	          "dragging a perspective corner records a new source-normalized quad and resets crop");
	iw3_edit_view_undo();
	iw3_check(t, iw3_image_edits_eq(iw3_edit_view_photo_edits(), &reviewed),
	          "undoing perspective also restores the crop it invalidated");

	iw3_edit_view_reset();
	iw3_image_release(ui_image);
	iw3_image_release(image);
}

void iw3_test_document_detection(dd_test* t)
{
	iw3_section(t, "Conservative document quadrilateral detection");

	static const double angles[9] = {-75.0, -48.0, -24.0, -12.0, 0.0, 17.0, 32.0, 48.0, 75.0};
	iw3_image* image = iw3_image_create(DD_PIXEL_BGRA8, 320, 280);

	for (size_t ai = 0; ai < 9; ++ai)
	{
		const double degrees = angles[ai];
		const double radians = degrees * 3.14159265358979323846 / 180.0;
		const double c = cos(radians);
		const double s = sin(radians);

		for (int di = 0; di < 2; ++di)
		{
			const bool dark = di == 1;
			for (int32_t y = 0; y < 280; ++y)
			{
				for (int32_t x = 0; x < 320; ++x)
				{
					const double u = (x - 160) * c + (y - 140) * s;
					const double v = -(x - 160) * s + (y - 140) * c;
					const bool page = fabs(u) < 85.0 && fabs(v) < 70.0;
					const bool text = fabs(u) < 60.0 && fabs(v) < 50.0 && ((int32_t)(v + 50.0) % 14) < 2;
					const bool bright = page && !text;
					const uint32_t level = (bright != dark) ? 230u : 35u;
					((uint32_t*)image->pixels.pixels)[(size_t)y * 320 + (size_t)x] =
						UINT32_C(0xff000000) | (level * UINT32_C(0x010101));
				}
			}
			iw3_quad detected;
			const bool found = iw3_detect_document(image, &detected);
			char msg[160];
			snprintf(msg, sizeof msg, "a rotated, contrasting page with text is detected (%.0f degrees, %s page)",
			         degrees, dark ? "dark" : "light");
			iw3_check(t, found, msg);
			if (found)
			{
				bool corners_on_page = true;
				for (size_t ci = 0; ci < 4; ++ci)
				{
					const double px = detected.corners[ci].x * 319.0 - 160.0;
					const double py = detected.corners[ci].y * 279.0 - 140.0;
					const double u = px * c + py * s;
					const double v = -px * s + py * c;
					corners_on_page = corners_on_page && fabs(fabs(u) - 85.0) < 4.0 && fabs(fabs(v) - 70.0) < 4.0;
				}
				iw3_check(t, corners_on_page,
				          "detected corners lie on the rotated page, not an axis-aligned bounding box");
			}
		}
	}
	iw3_image_release(image);

	iw3_image* background = iw3_image_create(DD_PIXEL_BGRA8, 240, 240);
	for (size_t i = 0; i < 240u * 240u; ++i)
	{
		((uint32_t*)background->pixels.pixels)[i] = UINT32_C(0xff888888);
	}
	iw3_quad unused;
	iw3_check(t, !iw3_detect_document(background, &unused), "a uniform background explicitly has no detected document");

	for (int32_t y = 0; y < 240; ++y)
	{
		for (int32_t x = 0; x < 240; ++x)
		{
			const int32_t dx = x - 120;
			const int32_t dy = y - 120;
			((uint32_t*)background->pixels.pixels)[(size_t)y * 240 + (size_t)x] =
				(dx * dx + dy * dy < 85 * 85) ? UINT32_C(0xffeeeeee) : UINT32_C(0xff222222);
		}
	}
	iw3_check(t, !iw3_detect_document(background, &unused),
	          "a bright circular object is rejected rather than fabricated into four corners");

	for (int32_t y = 0; y < 240; ++y)
	{
		for (int32_t x = 0; x < 240; ++x)
		{
			((uint32_t*)background->pixels.pixels)[(size_t)y * 240 + (size_t)x] =
				(((x / 8 + y / 8) % 2) == 0) ? UINT32_C(0xffeeeeee) : UINT32_C(0xff222222);
		}
	}
	iw3_check(t, !iw3_detect_document(background, &unused),
	          "a textured checkerboard is not arbitrarily called a document");

	const iw3_quad perspective_page = {{{0.22, 0.16}, {0.82, 0.25}, {0.88, 0.88}, {0.12, 0.78}}};
	for (int32_t y = 0; y < 240; ++y)
	{
		for (int32_t x = 0; x < 240; ++x)
		{
			bool inside = true;
			for (size_t i = 0; i < 4; ++i)
			{
				const iw3_corner a = perspective_page.corners[i];
				const iw3_corner b = perspective_page.corners[(i + 1) % 4];
				inside = inside && ((b.x - a.x) * ((double)y / 239.0 - a.y) -
				                    (b.y - a.y) * ((double)x / 239.0 - a.x)) > 0.0;
			}
			((uint32_t*)background->pixels.pixels)[(size_t)y * 240 + (size_t)x] =
				inside ? UINT32_C(0xffeeeeee) : UINT32_C(0xff222222);
		}
	}
	iw3_quad trapezoid_out;
	bool detected_perspective = iw3_detect_document(background, &trapezoid_out);
	if (detected_perspective)
	{
		for (size_t i = 0; i < 4; ++i)
		{
			detected_perspective = detected_perspective &&
			                       hypot(trapezoid_out.corners[i].x - perspective_page.corners[i].x,
			                             trapezoid_out.corners[i].y - perspective_page.corners[i].y) < 0.02;
		}
	}
	iw3_check(t, detected_perspective,
	          "a skewed quadrilateral is detected without replacing it by a rotated rectangle");

	for (int32_t y = 0; y < 240; ++y)
	{
		for (int32_t x = 0; x < 240; ++x)
		{
			((uint32_t*)background->pixels.pixels)[(size_t)y * 240 + (size_t)x] =
				(x < 160 && y > 25 && y < 220) ? UINT32_C(0xffeeeeee) : UINT32_C(0xff222222);
		}
	}
	iw3_check(t, !iw3_detect_document(background, &unused),
	          "a page clipped by the photo border has no fabricated fourth edge");

	for (size_t i = 0; i < 240u * 240u; ++i)
	{
		((uint32_t*)background->pixels.pixels)[i] = UINT32_C(0x00ffffff);
	}
	iw3_check(t, !iw3_detect_document(background, &unused), "invisible pixels provide no document evidence");
	iw3_image_release(background);
}

void iw3_test_bundled_webp(dd_test* t)
{
	iw3_section(t, "Bundled WebP lossless/lossy alpha and transactional failure");

	iw3_image* image = iw3_image_create(DD_PIXEL_BGRA8, 64, 48);
	for (int32_t y = 0; y < 48; ++y)
	{
		for (int32_t x = 0; x < 64; ++x)
		{
			((uint32_t*)image->pixels.pixels)[(size_t)y * 64 + (size_t)x] =
				((uint32_t)(x * 4) << 24) | ((uint32_t)(y * 4) << 16) | ((uint32_t)(x * 3) << 8) | 70u;
		}
	}

	iw3_array encoded;
	iw3_array_init(&encoded, sizeof(uint8_t));
	for (int li = 0; li < 2; ++li)
	{
		const bool lossless = li == 1;
		const bool enc_ok = webp_encode(image, 90, lossless, &encoded);
		int32_t width = 0;
		int32_t height = 0;
		iw3_check(t,
		          enc_ok && encoded.count > 0 && webp_probe(iw3_array_bytes(&encoded), &width, &height) &&
		              width == 64 && height == 48,
		          "the bundled encoder produces a probeable WebP independently of WIC extensions");
		iw3_image* decoded = iw3_load_webp(iw3_array_bytes(&encoded), false, (ld_size){0, 0}, false);
		iw3_check(t,
		          decoded != NULL && decoded->pixels.width == 64 && decoded->pixels.height == 48 &&
		              me_pixel_count(decoded) == me_pixel_count(image),
		          "both WebP modes decode to original dimensions");
		if (decoded != NULL && me_pixel_count(decoded) == me_pixel_count(image))
		{
			bool alpha = true;
			uint64_t colour_error = 0;
			uint64_t colour_samples = 0;
			const uint32_t* dp = me_pixels(decoded);
			const uint32_t* ip = me_pixels(image);
			const size_t n = me_pixel_count(image);
			for (size_t i = 0; i < n; ++i)
			{
				alpha = alpha && ((dp[i] >> 24) == (ip[i] >> 24));
				if ((ip[i] >> 24) < 64)
				{
					continue;
				}
				for (int shift = 0; shift <= 16; shift += 8)
				{
					colour_error += (uint64_t)abs((int)((dp[i] >> shift) & 255u) - (int)((ip[i] >> shift) & 255u));
					++colour_samples;
				}
			}
			iw3_check(t, alpha, "lossy and lossless WebP retain exact source alpha");
			if (lossless)
			{
				iw3_check(t, me_images_eq(decoded, image),
				          "lossless WebP round-trips BGRA exactly, including RGB beneath fully transparent pixels");
			}
			else
			{
				iw3_check(t, colour_samples > 0 && colour_error < colour_samples * 15,
				          "lossy WebP retains the generated photo's visible colour within compression tolerance");
			}
		}
		iw3_image_release(decoded);

		iw3_image* thumb = iw3_load_webp(iw3_array_bytes(&encoded), false, (ld_size){16, 16}, false);
		iw3_check(t, thumb != NULL && thumb->pixels.width == 16 && thumb->pixels.height == 12,
		          "WebP thumbnails obey both bounds and retain full-resolution dimensions");
		iw3_image_release(thumb);

		if (encoded.count > 16)
		{
			iw3_image* trunc = iw3_load_webp(dd_view_of(encoded.p, 16), false, (ld_size){0, 0}, false);
			iw3_check(t, trunc == NULL, "a truncated bitstream returns no partial image");
			iw3_image_release(trunc);
		}
	}
	iw3_array_free(&encoded);

	iw3_image invalid = *image;
	invalid.pixels.pixels = NULL;
	iw3_array empty_enc;
	iw3_array_init(&empty_enc, sizeof(uint8_t));
	iw3_image* empty_dec = iw3_load_webp(iw3_bytes_empty(), false, (ld_size){0, 0}, false);
	iw3_check(t, !webp_encode(&invalid, 90, false, &empty_enc) && empty_dec == NULL,
	          "invalid pixel buffers and empty WebP inputs are rejected");
	iw3_image_release(empty_dec);
	iw3_array_free(&empty_enc);

	uint8_t root_buf[IW3_PATH_CAP];
	const dd_string root = iw3_test_fixture_folder("iw30-webp-tests", dd_slice_of(root_buf, sizeof root_buf));
	dd_error err = {0};
	if (root.len == 0 || sys_dir_create(root, &err) != DD_OK)
	{
		iw3_check(t, false, "the WebP fixture directory can be reserved");
		iw3_image_release(image);
		return;
	}

	char path_buf[512];
	snprintf(path_buf, sizeof path_buf, "%.*s/alpha.webp", (int)root.len, (const char*)root.p);
	const dd_string path = iw3_cs(path_buf);

	iw3_file_encode_params params = iw3_file_encode_params_default();
	params.quality = 90;
	params.lossless = true;
	const bool saved = iw3_save_image(image, path, IW3_SAVE_WEBP, &params, false, NULL, NULL, NULL,
	                                  dd_slice_u8_make(NULL, 0));
	iw3_check(t, saved, "Files publishes bundled WebP through its temporary sibling protocol");
	if (!saved)
	{
		iw3_image_release(image);
		me_remove_tree(root);
		return;
	}

	iw3_file_snapshot snapshot;
	const bool has_snap = iw3_snapshot_file(path, &snapshot);
	uint8_t digest[32];
	const bool has_digest = iw3_file_digest(path, NULL, 0, digest);

	iw3_image* loaded = iw3_load_image(path);
	iw3_check(t, me_images_eq(loaded, image),
	          "normal file loading uses the bundled decoder for an exact lossless round trip");
	iw3_image_release(loaded);

	int32_t width = 0;
	int32_t height = 0;
	iw3_check(t, iw3_read_dimensions(path, &width, &height) && width == 64 && height == 48,
	          "normal dimension probing recognises bundled WebP");

	bool fail_unchanged = false;
	if (!iw3_save_image(&invalid, path, IW3_SAVE_WEBP, &params, true, NULL, NULL, NULL, dd_slice_u8_make(NULL, 0)))
	{
		uint8_t digest_after[32];
		fail_unchanged = iw3_test_file_identities_known()
		                     ? (has_snap && iw3_matches_snapshot(path, &snapshot))
		                     : (has_digest && iw3_file_digest(path, NULL, 0, digest_after) &&
		                        memcmp(digest, digest_after, 32) == 0);
	}
	iw3_check(t, fail_unchanged, "failed encoding leaves existing target identity and bytes unchanged");

	bool refused_unchanged = false;
	if (!iw3_save_image(image, path, IW3_SAVE_WEBP, &params, true, refuse_commit, NULL, NULL, dd_slice_u8_make(NULL, 0)))
	{
		uint8_t digest_after[32];
		refused_unchanged = iw3_test_file_identities_known()
		                        ? (has_snap && iw3_matches_snapshot(path, &snapshot))
		                        : (has_digest && iw3_file_digest(path, NULL, 0, digest_after) &&
		                           memcmp(digest, digest_after, 32) == 0);
	}
	iw3_check(t, refused_unchanged, "a refused commit discards temporary WebP without touching its destination");

	char absent_buf[512];
	snprintf(absent_buf, sizeof absent_buf, "%.*s/refused.webp", (int)root.len, (const char*)root.p);
	const dd_string absent = iw3_cs(absent_buf);
	const iw3_file_encode_params defaults = iw3_file_encode_params_default();
	sys_path_state absent_state = {0};
	iw3_check(t,
	          !iw3_save_image(image, absent, IW3_SAVE_WEBP, &defaults, false, refuse_commit, NULL, NULL,
	                          dd_slice_u8_make(NULL, 0)) &&
	              sys_path_state_get(absent, &absent_state, NULL) == DD_OK &&
	              absent_state.presence != SYS_PRESENCE_FOUND,
	          "refusing publication creates no destination");

	char race_buf[512];
	snprintf(race_buf, sizeof race_buf, "%.*s/race.webp", (int)root.len, (const char*)root.p);
	dd_string race = iw3_cs(race_buf);
	sys_file_info race_info;
	iw3_check(t,
	          !iw3_save_image(image, race, IW3_SAVE_WEBP, &defaults, false, race_commit, &race, NULL,
	                          dd_slice_u8_make(NULL, 0)) &&
	              sys_path_info(race, &race_info, NULL) == DD_OK && race_info.size == 13,
	          "a destination appearing during WebP encoding is never silently replaced");

	char missing_buf[512];
	snprintf(missing_buf, sizeof missing_buf, "%.*s/missing/failure.webp", (int)root.len, (const char*)root.p);
	iw3_check(t,
	          !iw3_save_image(image, iw3_cs(missing_buf), IW3_SAVE_WEBP, &defaults, true, NULL, NULL, NULL,
	                          dd_slice_u8_make(NULL, 0)),
	          "a failed temporary write never publishes a target");

	bool leaked = false;
	sys_dir_iter it = {0};
	if (sys_dir_open(root, &it, NULL) == DD_OK)
	{
		uint8_t name_buf[1024];
		sys_dir_entry entry;
		size_t count = 0;
		while (sys_dir_next(&it, (sys_dir_entries){&entry, 1}, dd_slice_of(name_buf, sizeof name_buf), &count, NULL) ==
		           DD_OK &&
		       count > 0)
		{
			if (entry.name.len >= 12 && memcmp(entry.name.p, ".libdesktop-", 12) == 0)
			{
				leaked = true;
			}
		}
		sys_dir_close(&it);
	}
	iw3_check(t, !leaked, "failed and refused WebP saves leave no temporary sibling behind");

	iw3_image_release(image);
	me_remove_tree(root);
}
