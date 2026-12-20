/* WP4 speed check: the legacy bench's operations on the same bench fixtures. The legacy bench, like the harnesses that
   wrote the goldens, is not in the repository (tests\golden\iw2x\README.md).
   Each line is "<fixture> <operation> <arguments> <median ms>", the median of five timed runs, as the legacy prints it. The
   bench is built by the iw2x_bench_wp4 target only and is not run by CTest. The fixtures are read from
   build\iw2x-wp4-bench through the golden fixture loader, so the path is relative to IW2X_GOLDEN_DIR. */

#include "iw_image.h"
#include "wp4_golden.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BENCH_RUNS 5
#define BENCH_FIXTURE_PREFIX "../../../../build/iw2x-wp4-bench/"
#define BENCH_DRAW_WIDTH 1280
#define BENCH_DRAW_HEIGHT 960

static double bench_frequency;

static double bench_ms(void)
{
	LARGE_INTEGER count;

	(void)QueryPerformanceCounter(&count);
	return (double)count.QuadPart * 1000.0 / bench_frequency;
}

static int bench_compare(const void* a, const void* b)
{
	const double x = *(const double*)a;
	const double y = *(const double*)b;

	return (x > y) - (x < y);
}

static double bench_median(double* times)
{
	qsort(times, BENCH_RUNS, sizeof *times, bench_compare);
	return times[BENCH_RUNS / 2];
}

static iw_status bench_thumb(const iw_image* image, bool high_quality, int32_t width, int32_t height)
{
	iw_thumb_request request;
	iw_thumb_shape shape;
	iw_error error;
	iw_arena arena;
	iw_status status;

	request.box_width = width;
	request.box_height = height;
	request.high_quality = high_quality;
	iw_arena_init_growable(&arena, 64u * 1024u);
	status = iw_thumb_plan(image, &request, &shape, &error);
	if (status == IW_OK)
	{
		const size_t entries = iw_palette_entries(shape.format);
		const size_t need = entries != 0 ? iw_thumb_palette_offset(&shape) + entries * sizeof(uint32_t)
		                                 : (size_t)shape.stride * (size_t)shape.height;
		const iw_slice_u8 slot = iw_arena_bytes(&arena, need);

		status = iw_thumb_render(image, &request, &shape, slot, &arena, &error);
	}
	iw_arena_free(&arena);
	return status;
}

static iw_status bench_scale(const iw_page* page, int32_t filter, int32_t width, int32_t height)
{
	static const iw_progress no_progress = {0};
	iw_arena arena;
	iw_page out;
	iw_error error;
	iw_status status;

	iw_arena_init_growable(&arena, 64u * 1024u);
	status = iw_scale_page(page, width, height, filter, &arena, &out, no_progress, &error);
	iw_arena_free(&arena);
	return status;
}

static iw_status bench_preview(const iw_image* image, bool high_quality, int32_t width, int32_t height)
{
	iw_arena scratch;
	iw_image out;
	iw_error error;
	iw_status status;

	iw_arena_init_growable(&scratch, 64u * 1024u);
	iw_image_init(&out);
	status = iw_create_preview(image, width, height, high_quality, &scratch, &out, &error);
	iw_image_free(&out);
	iw_arena_free(&scratch);
	return status;
}

/* Times iw_draw_page into a DIB of the bench size. The DIB is cleared before each timed run, which the legacy does too. */
static double bench_draw(HDC dc, const iw_page* page, uint32_t* bits, RECT destination)
{
	double times[BENCH_RUNS];
	int run;

	for (run = 0; run < BENCH_RUNS; ++run)
	{
		double begin;

		memset(bits, 0, (size_t)BENCH_DRAW_WIDTH * BENCH_DRAW_HEIGHT * sizeof(uint32_t));
		begin = bench_ms();
		iw_draw_page(dc, page, destination);
		times[run] = bench_ms() - begin;
	}
	return bench_median(times);
}

static bool bench_run_fixture(const char* name, HDC dc, uint32_t* bits)
{
	static const bool high_quality_modes[2] = {false, true};
	static const int32_t filters[3] = {0, 6, 14};
	char path[256];
	iw_arena arena;
	iw_page page;
	iw_error error;
	iw_image image;
	RECT draw_rect;
	double times[BENCH_RUNS];
	int i;
	int run;

	(void)snprintf(path, sizeof path, "%s%s", BENCH_FIXTURE_PREFIX, name);
	iw_arena_init_growable(&arena, 64u * 1024u);
	if (!wp4_fixture_load(path, &arena, &page, &error))
	{
		(void)fprintf(stderr, "cannot load %s: %s\n", path, error.text);
		iw_arena_free(&arena);
		return false;
	}
	iw_image_init(&image);
	if (iw_image_append_page(&image, &page) != IW_OK)
	{
		(void)fprintf(stderr, "cannot make an image of %s\n", path);
		return false;
	}

	for (i = 0; i < 2; ++i)
	{
		for (run = 0; run < BENCH_RUNS; ++run)
		{
			const double begin = bench_ms();

			if (bench_thumb(&image, high_quality_modes[i], 160, 120) != IW_OK) return false;
			times[run] = bench_ms() - begin;
		}
		(void)printf("%s thumb %d 160 120 %.3f\n", name, i, bench_median(times));
	}

	for (i = 0; i < 3; ++i)
	{
		for (run = 0; run < BENCH_RUNS; ++run)
		{
			const double begin = bench_ms();

			if (bench_scale(&page, filters[i], 800, 600) != IW_OK) return false;
			times[run] = bench_ms() - begin;
		}
		(void)printf("%s scale %d 800 600 %.3f\n", name, filters[i], bench_median(times));
	}

	for (run = 0; run < BENCH_RUNS; ++run)
	{
		const double begin = bench_ms();

		if (bench_preview(&image, true, 320, 240) != IW_OK) return false;
		times[run] = bench_ms() - begin;
	}
	(void)printf("%s preview 1 320 240 %.3f\n", name, bench_median(times));

	draw_rect.left = 0;
	draw_rect.top = 0;
	draw_rect.right = BENCH_DRAW_WIDTH;
	draw_rect.bottom = BENCH_DRAW_HEIGHT;
	(void)printf("%s draw %d %d %.3f\n", name, BENCH_DRAW_WIDTH, BENCH_DRAW_HEIGHT,
	             bench_draw(dc, &page, bits, draw_rect));

	iw_image_free(&image);
	iw_arena_free(&arena);
	return true;
}

int main(void)
{
	static const char* const fixtures[] = {"big-photo24", "big-photo32", "big-pal8"};
	LARGE_INTEGER frequency;
	BITMAPINFO info;
	HDC dc;
	HBITMAP bitmap;
	HGDIOBJ previous;
	void* bits = NULL;
	size_t f;
	int status = 0;

	(void)QueryPerformanceFrequency(&frequency);
	bench_frequency = (double)frequency.QuadPart;

	memset(&info, 0, sizeof info);
	info.bmiHeader.biSize = sizeof info.bmiHeader;
	info.bmiHeader.biWidth = BENCH_DRAW_WIDTH;
	info.bmiHeader.biHeight = -BENCH_DRAW_HEIGHT;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	info.bmiHeader.biCompression = BI_RGB;
	dc = CreateCompatibleDC(NULL);
	bitmap = dc != NULL ? CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, NULL, 0) : NULL;
	if (bitmap == NULL || bits == NULL)
	{
		(void)fprintf(stderr, "cannot make the bench DIB\n");
		return 1;
	}
	previous = SelectObject(dc, bitmap);

	for (f = 0; f < sizeof fixtures / sizeof fixtures[0]; ++f)
	{
		if (!bench_run_fixture(fixtures[f], dc, (uint32_t*)bits))
		{
			status = 1;
			break;
		}
	}

	SelectObject(dc, previous);
	DeleteObject(bitmap);
	DeleteDC(dc);
	return status;
}
