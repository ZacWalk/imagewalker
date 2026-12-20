/* ImageWalker 2.0, 2.2 and 2.3 in C: the edit stack (WP4).

   iw_apply_edits runs the geometry of ApplyEditGeometry (rotate, warp, crop) and then the colour of ApplyEditColor, in
   the legacy's order (Legacy.h about 4150-4220). The warp is ApplyWarp with its BuildWarp, ShrinkToWarpedPicture and
   SampleWarp (about 3552-4150); the crop bounds are ImageEdits::CropBounds (about 3556). The colour is the
   ColorTransform of the modern ImageEdits.h that the legacy calls. AutoColor and AutoStraighten (Legacy.h about
   4224-4270) use the histogram and the straighten search of ImageEdits.h. That search streams its luma grid, since it
   has no arena to keep the grid in. Each formula keeps the legacy's order of operations, because the golden files
   compare bytes. */

#include "iw_image.h"
#include "iw_rect.h"

#include <math.h>
#include <string.h>

/* Pixels move in runs of this many, so no buffer is sized by the picture. */
#define EDIT_RUN 256

/* The straighten grid is at most 767 samples a side: the picture itself when it is under 768 pixels across, and fewer
   once sampled. Its bins cover twice the width plus height, plus two. */
#define EDIT_GRID_SIDE 768
#define EDIT_GRID_BINS (2 * (2 * EDIT_GRID_SIDE) + 2)

/* The legacy's s_pi, which the modern header's pi repeats. */
#define EDIT_PI 3.14159265358979323846

/* A warp sampled in 16.16 is exact only this far from the origin; beyond it a pixel is divided out in double. */
#define EDIT_FIXED_LIMIT 30000.0

typedef struct edit_matrix
{
	double m[9];
} edit_matrix;

typedef struct edit_tone
{
	int32_t table[3][256];
	double saturation;
	double vibrance;
	bool changed;
	bool change_saturation;
} edit_tone;

typedef struct edit_histogram
{
	uint64_t blues[256];
	uint64_t luminance[256];
	uint64_t reds[256];
	uint64_t total;
} edit_histogram;

typedef struct edit_grid
{
	const iw_page* frame;
	int32_t step;
	int32_t width;
	int32_t height;
	int32_t bins;
	int32_t offset;
	int32_t rows[3][EDIT_GRID_SIDE];
	double across[EDIT_GRID_BINS];
	double upright[EDIT_GRID_BINS];
} edit_grid;

enum
{
	EDGE_LEFT,
	EDGE_TOP,
	EDGE_RIGHT,
	EDGE_BOTTOM
};

static int32_t clamp_int(int32_t value, int32_t low, int32_t high)
{
	return value < low ? low : (value > high ? high : value);
}

static int32_t abs_int(int32_t value)
{
	return value < 0 ? -value : value;
}

/* A double truncated to an int32 as the legacy's static_cast<int> does on x86: a value out of range, or not a number,
   gives INT32_MIN. */
static int32_t to_int32(double value)
{
	if (!(value > -2147483649.0 && value < 2147483648.0)) return INT32_MIN;
	return (int32_t)value;
}

/* ToFixed: 16.16, rounded down so the fraction is positive. */
static int32_t to_fixed(double value)
{
	return to_int32(floor(value * 65536.0));
}

static int32_t run_length(int32_t remaining)
{
	return remaining < EDIT_RUN ? remaining : EDIT_RUN;
}

static bool has_warp(const iw_edits* edits)
{
	return edits->straighten != 0 || edits->perspective_h != 0 || edits->perspective_v != 0;
}

static bool has_crop(const iw_edits* edits)
{
	return !iw_rect_is_empty(edits->crop);
}

static bool has_geometry(const iw_edits* edits)
{
	return edits->rotate != 0 || has_warp(edits) || has_crop(edits);
}

static bool has_colour(const iw_edits* edits)
{
	return edits->brightness != 0 || edits->contrast != 0 || edits->darks != 0 || edits->midtones != 0 ||
	       edits->lights != 0 || edits->saturation != 0 || edits->vibrance != 0 || edits->temperature != 0 ||
	       edits->tint != 0;
}

static iw_status edit_failure(iw_error* error, iw_status status)
{
	iw_error_set(error, status,
	             status == IW_RESOURCE_LIMIT ? "Not enough memory to edit the picture."
	                                         : "The picture could not be edited.");
	return status;
}

static void set_size(iw_image* out)
{
	if (out->page_count == 0) return;
	out->width = out->pages[0].width;
	out->height = out->pages[0].height;
}

/* The union of the pages' rectangles: IW::Image::GetBoundingRect. */
static RECT bounding_rect(const iw_page* pages, uint32_t count)
{
	RECT rc = {0, 0, 0, 0};
	uint32_t i;

	if (count == 0) return rc;
	rc.left = pages[0].left;
	rc.top = pages[0].top;
	rc.right = pages[0].left + pages[0].width;
	rc.bottom = pages[0].top + pages[0].height;
	for (i = 1; i < count; ++i)
	{
		const int32_t right = pages[i].left + pages[i].width;
		const int32_t bottom = pages[i].top + pages[i].height;

		if (pages[i].left < rc.left) rc.left = pages[i].left;
		if (pages[i].top < rc.top) rc.top = pages[i].top;
		if (right > rc.right) rc.right = right;
		if (bottom > rc.bottom) rc.bottom = bottom;
	}
	return rc;
}

/* IW::Image::Normalize: when the pages do not start at the origin, all of them move so their common corner does. */
static void normalise_pages(iw_page* pages, uint32_t count)
{
	const RECT bounds = bounding_rect(pages, count);
	uint32_t i;

	if (count == 0 || (bounds.left == 0 && bounds.top == 0)) return;
	for (i = 0; i < count; ++i)
	{
		pages[i].left -= (int32_t)bounds.left;
		pages[i].top -= (int32_t)bounds.top;
	}
}

/* CopyExtraInfo, and the palette when the output has one: its format is the source's whenever it has entries. */
static void copy_page_info(iw_page* out, const iw_page* in)
{
	const uint32_t entries = iw_palette_entries(out->format);

	if (entries != 0) memcpy(out->palette, in->palette, sizeof(uint32_t) * entries);
	out->flags = in->flags;
	out->background = in->background;
	out->transparent = in->transparent;
	out->time_delay_ms = in->time_delay_ms;
}

/* ---- Warp -------------------------------------------------------------------------------------------------------- */

static edit_matrix matrix_identity(void)
{
	const edit_matrix r = {{1, 0, 0, 0, 1, 0, 0, 0, 1}};
	return r;
}

/* The legacy's Matrix3 product: each entry sums its three products in order, from zero. */
static edit_matrix matrix_multiply(const edit_matrix* a, const edit_matrix* b)
{
	edit_matrix r;
	int32_t i;
	int32_t j;
	int32_t k;

	for (i = 0; i < 3; ++i)
	{
		for (j = 0; j < 3; ++j)
		{
			double sum = 0.0;

			for (k = 0; k < 3; ++k) sum += a->m[i * 3 + k] * b->m[k * 3 + j];
			r.m[i * 3 + j] = sum;
		}
	}
	return r;
}

static bool matrix_invert(const edit_matrix* in, edit_matrix* out)
{
	const double a = in->m[0];
	const double b = in->m[1];
	const double c = in->m[2];
	const double d = in->m[3];
	const double e = in->m[4];
	const double f = in->m[5];
	const double g = in->m[6];
	const double h = in->m[7];
	const double k = in->m[8];
	const double cof_a = e * k - f * h;
	const double cof_b = -(d * k - f * g);
	const double cof_c = d * h - e * g;
	const double det = a * cof_a + b * cof_b + c * cof_c;
	double inv;

	if (fabs(det) < 1e-12) return false;
	inv = 1.0 / det;
	out->m[0] = cof_a * inv;
	out->m[1] = -(b * k - c * h) * inv;
	out->m[2] = (b * f - c * e) * inv;
	out->m[3] = cof_b * inv;
	out->m[4] = (a * k - c * g) * inv;
	out->m[5] = -(a * f - c * d) * inv;
	out->m[6] = cof_c * inv;
	out->m[7] = -(a * h - b * g) * inv;
	out->m[8] = (a * e - b * d) * inv;
	return true;
}

/* The warp about the centre of a cx by cy frame: rotation for straighten, then the perspective rows, then a zoom that
   keeps the frame filled. */
static edit_matrix build_warp(const iw_edits* edits, int32_t cx, int32_t cy)
{
	const double half_x = cx / 2.0;
	const double half_y = cy / 2.0;
	const double angle = (edits->straighten / 10.0) * EDIT_PI / 180.0;
	const double cs = cos(angle);
	const double sn = sin(angle);
	const double scale = 1.0 + 0.5 * (fabs((double)edits->perspective_h) + fabs((double)edits->perspective_v)) / 100.0;
	edit_matrix to_origin = matrix_identity();
	edit_matrix from_origin = matrix_identity();
	edit_matrix rotate = matrix_identity();
	edit_matrix perspective = matrix_identity();
	edit_matrix zoom = matrix_identity();
	edit_matrix product;

	to_origin.m[2] = -half_x;
	to_origin.m[5] = -half_y;
	from_origin.m[2] = half_x;
	from_origin.m[5] = half_y;
	rotate.m[0] = cs;
	rotate.m[1] = -sn;
	rotate.m[3] = sn;
	rotate.m[4] = cs;
	if (half_x > 0) perspective.m[6] = (edits->perspective_h / 100.0) * 0.5 / half_x;
	if (half_y > 0) perspective.m[7] = (edits->perspective_v / 100.0) * 0.5 / half_y;
	zoom.m[0] = scale;
	zoom.m[4] = scale;

	product = matrix_multiply(&rotate, &to_origin);
	product = matrix_multiply(&zoom, &product);
	product = matrix_multiply(&perspective, &product);
	return matrix_multiply(&from_origin, &product);
}

static bool is_covered(const edit_matrix* inverse, double x, double y, int32_t cx, int32_t cy)
{
	const double w = inverse->m[6] * x + inverse->m[7] * y + inverse->m[8];
	double sx;
	double sy;

	if (fabs(w) < 1e-9) return false;
	sx = (inverse->m[0] * x + inverse->m[1] * y + inverse->m[2]) / w;
	sy = (inverse->m[3] * x + inverse->m[4] * y + inverse->m[5]) / w;
	return sx >= 0 && sy >= 0 && sx <= (double)cx && sy <= (double)cy;
}

/* Whether the warped picture covers the rectangle's edges, sampled sixteen steps along each. */
static bool is_rect_covered(const edit_matrix* inverse, RECT rc, int32_t cx, int32_t cy)
{
	const int32_t width = rc.right - rc.left;
	const int32_t height = rc.bottom - rc.top;
	int32_t i;

	for (i = 0; i <= 16; ++i)
	{
		const double x = (double)rc.left + (double)(width * i) / 16.0;
		const double y = (double)rc.top + (double)(height * i) / 16.0;

		if (!is_covered(inverse, x, (double)rc.top, cx, cy) || !is_covered(inverse, x, (double)rc.bottom, cx, cy) ||
		    !is_covered(inverse, (double)rc.left, y, cx, cy) || !is_covered(inverse, (double)rc.right, y, cx, cy))
		{
			return false;
		}
	}
	return true;
}

static int32_t edge_value(const RECT* rc, int32_t edge)
{
	switch (edge)
	{
	case EDGE_LEFT: return (int32_t)rc->left;
	case EDGE_TOP: return (int32_t)rc->top;
	case EDGE_RIGHT: return (int32_t)rc->right;
	default: return (int32_t)rc->bottom;
	}
}

static void set_edge_value(RECT* rc, int32_t edge, int32_t value)
{
	switch (edge)
	{
	case EDGE_LEFT: rc->left = value; break;
	case EDGE_TOP: rc->top = value; break;
	case EDGE_RIGHT: rc->right = value; break;
	default: rc->bottom = value; break;
	}
}

/* One side of rc moves towards target as far as the warped picture covers, found by bisection on a grid of 1/1000 of
   the way. */
static void grow_edge(const edit_matrix* inverse, RECT* rc, int32_t edge, int32_t target, int32_t cx, int32_t cy)
{
	const int32_t start = edge_value(rc, edge);
	const int32_t range = target - start;
	int32_t lo = 0;
	int32_t hi = 1000;

	set_edge_value(rc, edge, target);
	if (is_rect_covered(inverse, *rc, cx, cy)) return;
	while (hi - lo > 1)
	{
		const int32_t mid = (lo + hi) / 2;

		set_edge_value(rc, edge, start + iw_mul_div(range, mid, 1000));
		if (is_rect_covered(inverse, *rc, cx, cy)) lo = mid;
		else hi = mid;
	}
	set_edge_value(rc, edge, start + iw_mul_div(range, lo, 1000));
}

/* ShrinkToWarpedPicture: the largest rectangle around rc's centre that the warped picture covers, grown one side at a
   time from the centre pixel. */
static RECT shrink_to_warped(const iw_edits* edits, iw_size size, RECT rc)
{
	const edit_matrix basis = build_warp(edits, size.cx, size.cy);
	const int32_t centre_x = ((int32_t)rc.left + (int32_t)rc.right) / 2;
	const int32_t centre_y = ((int32_t)rc.top + (int32_t)rc.bottom) / 2;
	edit_matrix inverse;
	RECT out;

	if (!matrix_invert(&basis, &inverse)) return rc;
	out.left = centre_x;
	out.top = centre_y;
	out.right = centre_x + 1;
	out.bottom = centre_y + 1;
	if (!is_rect_covered(&inverse, out, size.cx, size.cy)) return out;
	grow_edge(&inverse, &out, EDGE_LEFT, (int32_t)rc.left, size.cx, size.cy);
	grow_edge(&inverse, &out, EDGE_RIGHT, (int32_t)rc.right, size.cx, size.cy);
	grow_edge(&inverse, &out, EDGE_TOP, (int32_t)rc.top, size.cx, size.cy);
	grow_edge(&inverse, &out, EDGE_BOTTOM, (int32_t)rc.bottom, size.cx, size.cy);
	return out;
}

/* Lerp of two premultiplied pixels, t in 0..256: each pair of bytes is kept apart so no product carries into the
   next. */
static uint32_t lerp_pixel(uint32_t a, uint32_t b, uint32_t t)
{
	const uint32_t it = 256u - t;
	const uint32_t lo = ((((a & 0x00FF00FFu) * it) + ((b & 0x00FF00FFu) * t)) >> 8) & 0x00FF00FFu;
	const uint32_t hi = ((((a >> 8) & 0x00FF00FFu) * it) + (((b >> 8) & 0x00FF00FFu) * t)) & 0xFF00FF00u;

	return lo | hi;
}

/* SampleWarp: bilinear over premultiplied source pixels in 16.16 coordinates. A tap outside the picture contributes
   nothing, and the result is unpremultiplied (the legacy's Unpremultiply, which iw_unpremultiply_fixed matches). */
static uint32_t sample_warp(const uint32_t* p, int32_t cx, int32_t cy, int32_t x16, int32_t y16)
{
	const int32_t x0 = iw_fixed_to_int(x16);
	const int32_t y0 = iw_fixed_to_int(y16);
	const uint32_t fx = ((uint32_t)x16 >> 8) & 0xFFu;
	const uint32_t fy = ((uint32_t)y16 >> 8) & 0xFFu;
	uint32_t c00 = 0;
	uint32_t c01 = 0;
	uint32_t c10 = 0;
	uint32_t c11 = 0;

	if (x0 < -1 || y0 < -1 || x0 >= cx || y0 >= cy) return 0;
	if (x0 >= 0 && y0 >= 0 && x0 + 1 < cx && y0 + 1 < cy)
	{
		const uint32_t* q = p + (size_t)y0 * (size_t)cx + (size_t)x0;

		c00 = q[0];
		c01 = q[1];
		c10 = q[(size_t)cx];
		c11 = q[(size_t)cx + 1];
	}
	else
	{
		const bool in_left = x0 >= 0 && x0 < cx;
		const bool in_right = x0 + 1 >= 0 && x0 + 1 < cx;
		const bool in_top = y0 >= 0 && y0 < cy;
		const bool in_bottom = y0 + 1 >= 0 && y0 + 1 < cy;
		const uint32_t* row_top = p + (size_t)(in_top ? y0 : 0) * (size_t)cx;
		const uint32_t* row_bottom = p + (size_t)(in_bottom ? y0 + 1 : 0) * (size_t)cx;

		if (in_top && in_left) c00 = row_top[x0];
		if (in_top && in_right) c01 = row_top[x0 + 1];
		if (in_bottom && in_left) c10 = row_bottom[x0];
		if (in_bottom && in_right) c11 = row_bottom[x0 + 1];
	}
	return iw_unpremultiply_fixed(lerp_pixel(lerp_pixel(c00, c01, fx), lerp_pixel(c10, c11, fx), fy));
}

static int32_t step_fixed(int32_t start, int32_t step, int32_t x)
{
	return (int32_t)((int64_t)start + (int64_t)x * step);
}

/* The rows of a warped page. Along a row the inverse map is stepped in 16.16 when it is affine and stays within the
   fixed range; otherwise each pixel is divided out in double. */
static void warp_rows(const uint32_t* source, int32_t cx, int32_t cy, const edit_matrix* inverse, uint32_t* line,
                      iw_page* out)
{
	const double* m = inverse->m;
	const bool affine = fabs(m[6]) < 1e-15 && fabs(m[7]) < 1e-15;
	int32_t y;
	int32_t x;

	for (y = 0; y < cy; ++y)
	{
		const double dy = y + 0.5;
		const double nx = m[0] * 0.5 + m[1] * dy + m[2];
		const double ny = m[3] * 0.5 + m[4] * dy + m[5];
		const double nw = m[6] * 0.5 + m[7] * dy + m[8];
		bool stepped = affine && fabs(nw) > 1e-9;

		if (stepped)
		{
			const double invw = 1.0 / nw;
			const double sx = nx * invw - 0.5;
			const double sy = ny * invw - 0.5;
			const double ex = sx + m[0] * invw * (cx - 1);
			const double ey = sy + m[3] * invw * (cx - 1);

			stepped = fabs(sx) < EDIT_FIXED_LIMIT && fabs(sy) < EDIT_FIXED_LIMIT && fabs(ex) < EDIT_FIXED_LIMIT &&
			          fabs(ey) < EDIT_FIXED_LIMIT;
			if (stepped)
			{
				const int32_t x16 = to_fixed(sx);
				const int32_t y16 = to_fixed(sy);
				const int32_t dx16 = to_fixed(m[0] * invw);
				const int32_t dy16 = to_fixed(m[3] * invw);

				for (x = 0; x < cx; ++x)
				{
					line[x] = sample_warp(source, cx, cy, step_fixed(x16, dx16, x), step_fixed(y16, dy16, x));
				}
			}
		}
		if (!stepped)
		{
			double px = nx;
			double py = ny;
			double pw = nw;

			for (x = 0; x < cx; ++x)
			{
				if (fabs(pw) < 1e-9)
				{
					line[x] = 0;
				}
				else
				{
					const double invw = 1.0 / pw;
					const double sx = px * invw - 0.5;
					const double sy = py * invw - 0.5;

					line[x] = (fabs(sx) < EDIT_FIXED_LIMIT && fabs(sy) < EDIT_FIXED_LIMIT)
					              ? sample_warp(source, cx, cy, to_fixed(sx), to_fixed(sy))
					              : 0;
				}
				px += m[0];
				py += m[3];
				pw += m[6];
			}
		}
		iw_page_set_line(out, y, 0, cx, line);
	}
}

/* ApplyWarp for one page: the page is read premultiplied, then every output pixel samples where the inverse map sends
   it. The output is 32-bit with alpha and the page's rectangle. */
static iw_status warp_page(const iw_page* in, const iw_edits* edits, iw_arena* arena, iw_page* out)
{
	const int32_t cx = in->width;
	const int32_t cy = in->height;
	const edit_matrix basis = build_warp(edits, cx, cy);
	edit_matrix inverse;
	size_t cells;
	uint32_t* source;
	uint32_t* line;
	iw_status status;
	int32_t y;

	if (!matrix_invert(&basis, &inverse)) return IW_FAILED;
	if (!iw_mul_size((size_t)cx, (size_t)cy, &cells)) return IW_RESOURCE_LIMIT;
	source = (uint32_t*)iw_arena_array(arena, cells, sizeof(uint32_t), _Alignof(uint32_t));
	line = (uint32_t*)iw_arena_array(arena, (size_t)cx, sizeof(uint32_t), _Alignof(uint32_t));
	if (source == NULL || line == NULL) return IW_RESOURCE_LIMIT;

	status = iw_page_alloc(arena, IW_PF_32_ALPHA, in->left, in->top, cx, cy, out);
	if (status != IW_OK) return status;
	copy_page_info(out, in);

	for (y = 0; y < cy; ++y)
	{
		uint32_t* row = source + (size_t)y * (size_t)cx;

		if (iw_page_has_source_alpha(in))
		{
			int32_t x;

			iw_page_read_straight_line(in, y, 0, cx, row);
			for (x = 0; x < cx; ++x) row[x] = iw_premultiply(row[x]);
		}
		else
		{
			iw_page_render_line(in, y, 0, cx, row);
		}
	}
	warp_rows(source, cx, cy, &inverse, line, out);
	return IW_OK;
}

/* ---- Geometry stages --------------------------------------------------------------------------------------------- */

static iw_status rotate_stage(const iw_page* in, uint32_t count, int32_t turns, iw_arena* arena, iw_page** out)
{
	iw_page* pages = (iw_page*)iw_arena_array(arena, count, sizeof(iw_page), _Alignof(iw_page));
	uint32_t i;

	if (pages == NULL) return IW_RESOURCE_LIMIT;
	for (i = 0; i < count; ++i)
	{
		const iw_status status = iw_rotate_page(&in[i], turns, arena, &pages[i]);

		if (status != IW_OK) return status;
	}
	normalise_pages(pages, count);
	*out = pages;
	return IW_OK;
}

static iw_status warp_stage(const iw_page* in, uint32_t count, const iw_edits* edits, iw_arena* arena, iw_page** out)
{
	iw_page* pages = (iw_page*)iw_arena_array(arena, count, sizeof(iw_page), _Alignof(iw_page));
	uint32_t i;

	if (pages == NULL) return IW_RESOURCE_LIMIT;
	for (i = 0; i < count; ++i)
	{
		const iw_status status = warp_page(&in[i], edits, arena, &pages[i]);

		if (status != IW_OK) return status;
	}
	normalise_pages(pages, count);
	*out = pages;
	return IW_OK;
}

/* Crop (the legacy's Crop) for one page: the part of the page inside rc is copied through the pixel rows, so the output
   keeps the page's format and palette. */
static iw_status crop_page(const iw_page* in, RECT rc, iw_arena* arena, iw_page* out)
{
	const int32_t width = (int32_t)(rc.right - rc.left);
	const int32_t height = (int32_t)(rc.bottom - rc.top);
	const int32_t start_x = (int32_t)rc.left - in->left;
	const int32_t start_y = (int32_t)rc.top - in->top;
	uint32_t run[EDIT_RUN];
	int32_t y;
	int32_t x0;
	iw_status status = iw_page_alloc(arena, in->format, (int32_t)rc.left, (int32_t)rc.top, width, height, out);

	if (status != IW_OK) return status;
	copy_page_info(out, in);
	for (y = 0; y < height; ++y)
	{
		for (x0 = 0; x0 < width; x0 += EDIT_RUN)
		{
			const int32_t n = run_length(width - x0);

			iw_page_get_line(in, start_y + y, start_x + x0, n, run);
			iw_page_set_line(out, y, x0, n, run);
		}
	}
	return IW_OK;
}

/* The pages that meet rect, each cropped to it; a page that does not meet it has no output. */
static iw_status crop_stage(const iw_page* in, uint32_t count, RECT rect, iw_arena* arena, iw_page** out,
                            uint32_t* out_count)
{
	iw_page* pages = (iw_page*)iw_arena_array(arena, count, sizeof(iw_page), _Alignof(iw_page));
	uint32_t n = 0;
	uint32_t i;

	if (pages == NULL) return IW_RESOURCE_LIMIT;
	for (i = 0; i < count; ++i)
	{
		const RECT page_rect = {in[i].left, in[i].top, in[i].left + in[i].width, in[i].top + in[i].height};
		RECT part;
		iw_status status;

		if (!iw_rect_intersect(&part, rect, page_rect)) continue;
		status = crop_page(&in[i], part, arena, &pages[n]);
		if (status != IW_OK) return status;
		++n;
	}
	normalise_pages(pages, n);
	*out = pages;
	*out_count = n;
	return IW_OK;
}

/* ApplyEditGeometry's pages: the rotation, then the warp, then the crop when it meets the picture. Each step's pages
   are in scratch. The result is always an array of page structs in scratch, which share their bitmaps with the source
   when no step applies. */
static iw_status geometry_pages(const iw_image* source, const iw_edits* edits, iw_arena* scratch, iw_page** out,
                                uint32_t* out_count)
{
	const uint32_t source_count = source->page_count;
	iw_page* pages;
	iw_page* next = NULL;
	uint32_t count = source_count;
	iw_status status = IW_OK;

	*out = NULL;
	*out_count = 0;
	if (count == 0) return IW_OK;
	pages = (iw_page*)iw_arena_array(scratch, count, sizeof(iw_page), _Alignof(iw_page));
	if (pages == NULL) return IW_RESOURCE_LIMIT;
	memcpy(pages, source->pages, sizeof(iw_page) * count);

	if ((edits->rotate & 3) != 0)
	{
		status = rotate_stage(pages, count, edits->rotate & 3, scratch, &next);
		if (status == IW_OK) pages = next;
	}
	if (status == IW_OK && has_warp(edits))
	{
		status = warp_stage(pages, count, edits, scratch, &next);
		if (status == IW_OK) pages = next;
	}
	if (status == IW_OK && has_crop(edits))
	{
		const RECT bounds = bounding_rect(pages, count);
		RECT rect;

		if (iw_rect_intersect(&rect, bounds, edits->crop))
		{
			status = crop_stage(pages, count, rect, scratch, &next, &count);
			if (status == IW_OK) pages = next;
		}
	}
	*out = pages;
	*out_count = count;
	return status;
}

/* ---- Colour ------------------------------------------------------------------------------------------------------ */

static double zone_weight(double tone, double centre)
{
	const double distance = fabs(tone - centre);

	return distance >= 0.5 ? 0.0 : 1.0 - distance * 2.0;
}

/* The per-channel tone curves of build_tone_tables, then the saturation and vibrance that ColorTransform applies. */
static void tone_build(edit_tone* tone, const iw_edits* edits)
{
	const double gain = 1.0 + edits->contrast / 100.0;
	const double offset = edits->brightness / 200.0;
	const double warm = edits->temperature / 400.0;
	const double green = edits->tint / 400.0;
	const double channel_offset[3] = {-warm, green, warm};
	int32_t c;
	int32_t index;

	for (c = 0; c < 3; ++c)
	{
		for (index = 0; index < 256; ++index)
		{
			double value = index / 255.0;

			value = 0.5 + (value - 0.5) * gain + offset + channel_offset[c];
			value += edits->darks / 200.0 * zone_weight(value, 0.0);
			value += edits->midtones / 200.0 * zone_weight(value, 0.5);
			value += edits->lights / 200.0 * zone_weight(value, 1.0);
			tone->table[c][index] = clamp_int(to_int32(value * 255.0 + 0.5), 0, 255);
		}
	}
	tone->saturation = 1.0 + edits->saturation / 100.0;
	tone->vibrance = edits->vibrance / 100.0;
	tone->changed = has_colour(edits);
	tone->change_saturation = edits->saturation != 0 || edits->vibrance != 0;
}

/* ColorTransform::apply_pixel. The bytes are taken as they lie: byte 0 through the first curve, byte 1 through the
   second, byte 2 through the third, and byte 3 (the alpha) unchanged. */
static uint32_t tone_pixel(const edit_tone* tone, uint32_t pixel)
{
	uint32_t alpha;
	int32_t blue;
	int32_t green;
	int32_t red;

	if (!tone->changed) return pixel;
	alpha = pixel & 0xFF000000u;
	blue = tone->table[0][pixel & 0xFFu];
	green = tone->table[1][(pixel >> 8) & 0xFFu];
	red = tone->table[2][(pixel >> 16) & 0xFFu];
	if (tone->change_saturation)
	{
		const double gray = 0.114 * blue + 0.587 * green + 0.299 * red;
		int32_t highest = blue > green ? blue : green;
		int32_t lowest = blue < green ? blue : green;
		double current;
		double scale;

		if (red > highest) highest = red;
		if (red < lowest) lowest = red;
		current = highest > 0 ? (double)(highest - lowest) / highest : 0.0;
		scale = tone->saturation + tone->vibrance * (1.0 - current);
		blue = to_int32(gray + (blue - gray) * scale + 0.5);
		green = to_int32(gray + (green - gray) * scale + 0.5);
		red = to_int32(gray + (red - gray) * scale + 0.5);
	}
	return alpha | ((uint32_t)iw_byte_clamp(red) << 16) | ((uint32_t)iw_byte_clamp(green) << 8) |
	       (uint32_t)iw_byte_clamp(blue);
}

/* ApplyEditColor for one page. A palette picture transforms its entries and keeps its indices; any other picture is
   read and written a pixel at a time, and grey becomes 24-bit when a temperature or tint would colour it. */
static iw_status colour_page(const iw_page* in, const edit_tone* tone, const iw_edits* edits, iw_arena* arena,
                             iw_page* out)
{
	const iw_pixel_format format = in->format == IW_PF_GRAY8 && (edits->temperature != 0 || edits->tint != 0)
	                                   ? IW_PF_24
	                                   : in->format;
	const uint32_t entries = iw_palette_entries(in->format);
	uint32_t run[EDIT_RUN];
	uint32_t i;
	int32_t y;
	int32_t x0;
	iw_status status = iw_page_alloc(arena, format, in->left, in->top, in->width, in->height, out);

	if (status != IW_OK) return status;
	copy_page_info(out, in);
	if (entries != 0)
	{
		for (i = 0; i < entries; ++i) out->palette[i] = tone_pixel(tone, in->palette[i]);
		for (y = 0; y < in->height; ++y) memcpy(iw_page_row(out, y), iw_page_row(in, y), in->stride);
		return IW_OK;
	}
	for (y = 0; y < in->height; ++y)
	{
		for (x0 = 0; x0 < in->width; x0 += EDIT_RUN)
		{
			const int32_t n = run_length(in->width - x0);
			int32_t k;

			iw_page_get_line(in, y, x0, n, run);
			for (k = 0; k < n; ++k) run[k] = tone_pixel(tone, run[k]);
			iw_page_set_line(out, y, x0, n, run);
		}
	}
	return IW_OK;
}

/* The colour pages of in, appended to out, which must already hold the metadata. They are normalised, as the legacy
   does. */
static iw_status colour_into(const iw_page* in, uint32_t count, const iw_edits* edits, iw_image* out)
{
	const uint32_t first = out->page_count;
	edit_tone tone;
	uint32_t i;
	iw_status status = IW_OK;

	tone_build(&tone, edits);
	for (i = 0; i < count && status == IW_OK; ++i)
	{
		iw_page page;

		status = colour_page(&in[i], &tone, edits, &out->arena, &page);
		if (status == IW_OK) status = iw_image_append_page(out, &page);
	}
	if (status == IW_OK && out->page_count > first) normalise_pages(out->pages + first, out->page_count - first);
	return status;
}

/* The source's metadata and camera settings, as IterateImageMetaData copies them, but without the pages and without the
   untouched file bytes, which describe the source's pixels. */
static iw_status carry_metadata(iw_image* out, const iw_image* source)
{
	iw_image view = *source;

	view.pages = NULL;
	view.page_count = 0;
	view.raw_bytes = (iw_view_u8){NULL, 0};
	return iw_image_copy(out, &view);
}

/* The metadata of source with the pages in scratch, copied into out. */
static iw_status build_result(iw_image* out, const iw_image* source, iw_page* pages, uint32_t count)
{
	iw_image view = *source;

	view.pages = pages;
	view.page_count = count;
	view.raw_bytes = (iw_view_u8){NULL, 0};
	return iw_image_copy(out, &view);
}

/* ---- Public edit functions --------------------------------------------------------------------------------------- */

iw_status iw_apply_edit_geometry(const iw_image* source, const iw_edits* edits, iw_arena* scratch, iw_image* out,
                                 iw_error* error)
{
	const iw_arena_mark mark = iw_arena_save(scratch);
	iw_status status;

	if (!has_geometry(edits))
	{
		status = iw_image_copy(out, source);
	}
	else
	{
		iw_page* pages = NULL;
		uint32_t count = 0;

		status = geometry_pages(source, edits, scratch, &pages, &count);
		if (status == IW_OK) status = build_result(out, source, pages, count);
	}
	iw_arena_restore(scratch, mark);
	if (status != IW_OK) return edit_failure(error, status);
	set_size(out);
	return IW_OK;
}

iw_status iw_apply_edit_colour(const iw_image* source, const iw_edits* edits, iw_arena* scratch, iw_image* out,
                               iw_error* error)
{
	iw_status status;

	(void)scratch;
	status = carry_metadata(out, source);
	if (status == IW_OK) status = colour_into(source->pages, source->page_count, edits, out);
	if (status != IW_OK) return edit_failure(error, status);
	set_size(out);
	return IW_OK;
}

iw_status iw_apply_edits(const iw_image* source, const iw_edits* edits, iw_arena* scratch, iw_image* out,
                         iw_error* error)
{
	iw_arena_mark mark;
	iw_page* pages = NULL;
	uint32_t count = 0;
	iw_status status;

	if (!has_colour(edits)) return iw_apply_edit_geometry(source, edits, scratch, out, error);
	if (!has_geometry(edits)) return iw_apply_edit_colour(source, edits, scratch, out, error);

	mark = iw_arena_save(scratch);
	status = geometry_pages(source, edits, scratch, &pages, &count);
	if (status == IW_OK) status = carry_metadata(out, source);
	if (status == IW_OK) status = colour_into(pages, count, edits, out);
	iw_arena_restore(scratch, mark);
	if (status != IW_OK) return edit_failure(error, status);
	set_size(out);
	return IW_OK;
}

iw_size iw_edit_transformed_size(const iw_edits* edits, iw_size source)
{
	iw_size size = source;

	if (edits->rotate == 1 || edits->rotate == 3)
	{
		const int32_t cx = size.cx;

		size.cx = size.cy;
		size.cy = cx;
	}
	return size;
}

RECT iw_edit_crop_bounds(const iw_edits* edits, iw_size source)
{
	const iw_size size = iw_edit_transformed_size(edits, source);
	RECT rc = {0, 0, size.cx, size.cy};

	if (size.cx < 2 || size.cy < 2) return rc;
	if (edits->straighten != 0)
	{
		const double angle = fabs(edits->straighten / 10.0) * EDIT_PI / 180.0;
		const double sa = fabs(sin(angle));
		const double ca = fabs(cos(angle));
		const double w = size.cx;
		const double h = size.cy;
		const bool wide = w >= h;
		const double long_side = wide ? w : h;
		const double short_side = wide ? h : w;
		double wr;
		double hr;
		int32_t cx;
		int32_t cy;

		if (short_side <= 2.0 * sa * ca * long_side || fabs(sa - ca) < 1e-10)
		{
			const double half = 0.5 * short_side;

			wr = wide ? half / sa : half / ca;
			hr = wide ? half / ca : half / sa;
		}
		else
		{
			const double cos2a = ca * ca - sa * sa;

			wr = (w * ca - h * sa) / cos2a;
			hr = (h * ca - w * sa) / cos2a;
		}
		cx = clamp_int(to_int32(wr), 1, size.cx);
		cy = clamp_int(to_int32(hr), 1, size.cy);
		rc.left = (size.cx - cx) / 2;
		rc.top = (size.cy - cy) / 2;
		rc.right = rc.left + cx;
		rc.bottom = rc.top + cy;
	}
	if (edits->perspective_h != 0 || edits->perspective_v != 0) rc = shrink_to_warped(edits, size, rc);
	return rc;
}

/* ---- Auto adjustments -------------------------------------------------------------------------------------------- */

/* The pixels of columns x to x + count - 1 of row y, as the legacy's copy_bgra gives them: a palette index through the
   palette, with the alpha of the transparent index cleared, and any other format as GetLine reads it. */
static void edit_bgra_run(const iw_page* page, int32_t y, int32_t x, int32_t count, uint32_t* out)
{
	const bool indexed = iw_palette_entries(page->format) != 0;
	const bool transparent = (page->flags & IW_PAGE_HAS_TRANSPARENT) != 0;
	int32_t i;

	iw_page_get_line(page, y, x, count, out);
	if (!indexed) return;
	for (i = 0; i < count; ++i)
	{
		const uint32_t index = out[i];

		out[i] = page->palette[index];
		if (transparent && index == page->transparent) out[i] &= 0x00FFFFFFu;
	}
}

static void histogram_add(edit_histogram* histogram, uint32_t pixel)
{
	const uint32_t alpha = pixel >> 24;
	const uint32_t tone = ((pixel >> 16 & 0xFFu) * 77u + (pixel >> 8 & 0xFFu) * 150u + (pixel & 0xFFu) * 29u) >> 8;

	histogram->blues[pixel & 0xFFu] += alpha;
	histogram->luminance[tone] += alpha;
	histogram->reds[pixel >> 16 & 0xFFu] += alpha;
	histogram->total += alpha;
}

static int32_t histogram_percentile(const uint64_t* counts, uint64_t total, double fraction)
{
	uint64_t target = (uint64_t)ceil((double)total * fraction);
	uint64_t running = 0;
	int32_t level;

	if (target < 1) target = 1;
	for (level = 0; level < 256; ++level)
	{
		running += counts[level];
		if (running >= target) return level;
	}
	return 255;
}

/* ImageEdits' auto_color: contrast and brightness stretch the middle 98% of the luminance, and temperature closes the
   red and blue means. False when the histogram holds nothing. */
static bool auto_color_values(const edit_histogram* histogram, iw_edits* value)
{
	double mean_blue = 0.0;
	double mean_red = 0.0;
	int32_t low;
	int32_t high;
	int32_t level;

	if (histogram->total == 0) return false;
	low = histogram_percentile(histogram->luminance, histogram->total, 0.01);
	high = histogram_percentile(histogram->luminance, histogram->total, 0.99);
	value->contrast = 0;
	value->brightness = 0;
	if (high > low)
	{
		const double gain = 255.0 / (double)(high - low);
		const double middle = (double)(low + high) / 2.0;
		double applied;

		value->contrast = clamp_int(to_int32((gain - 1.0) * 100.0), -100, 100);
		applied = 1.0 + value->contrast / 100.0;
		value->brightness = clamp_int(to_int32(applied * (127.5 - middle) / 127.5 * 100.0), -100, 100);
	}
	for (level = 0; level < 256; ++level)
	{
		mean_blue += (double)level * (double)histogram->blues[level];
		mean_red += (double)level * (double)histogram->reds[level];
	}
	mean_blue /= (double)histogram->total;
	mean_red /= (double)histogram->total;
	value->temperature = clamp_int(to_int32((mean_blue - mean_red) * 400.0 / 510.0), -100, 100);
	return true;
}

void iw_auto_colour(const iw_image* source, iw_edits* edits)
{
	edit_histogram histogram;
	iw_edits value;
	uint32_t p;

	memset(&histogram, 0, sizeof histogram);
	for (p = 0; p < source->page_count; ++p)
	{
		const iw_page* page = &source->pages[p];
		uint32_t run[EDIT_RUN];
		int32_t y;
		int32_t x0;

		for (y = 0; y < page->height; ++y)
		{
			for (x0 = 0; x0 < page->width; x0 += EDIT_RUN)
			{
				const int32_t n = run_length(page->width - x0);
				int32_t k;

				edit_bgra_run(page, y, x0, n, run);
				for (k = 0; k < n; ++k) histogram_add(&histogram, run[k]);
			}
		}
	}
	value = *edits;
	if (auto_color_values(&histogram, &value))
	{
		edits->brightness = value.brightness;
		edits->contrast = value.contrast;
		edits->temperature = value.temperature;
	}
}

/* The luma of one row of the grid: the sample at each column, from source row sample_row * step. */
static void grid_row(const edit_grid* grid, int32_t sample_row, int32_t* luma)
{
	int32_t x;

	for (x = 0; x < grid->width; ++x)
	{
		uint32_t pixel = 0;
		uint32_t weighted;

		edit_bgra_run(grid->frame, sample_row * grid->step, x * grid->step, 1, &pixel);
		weighted = (pixel >> 16 & 255u) * 77u + (pixel >> 8 & 255u) * 151u + (pixel & 255u) * 28u;
		luma[x] = (pixel >> 24) == 0 ? 0 : (int32_t)(weighted >> 8);
	}
}

/* The sharpness of the grid's edges at one angle: the legacy's band_sharpness over its across and upright points,
   streamed here rather than kept. The number of points of each family goes to the two counts. */
static double grid_sharpness(edit_grid* grid, double cosine, double sine, int32_t* across_count, int32_t* upright_count)
{
	int32_t* above = grid->rows[0];
	int32_t* middle = grid->rows[1];
	int32_t* below = grid->rows[2];
	int32_t* spare;
	int32_t y;
	int32_t x;
	int32_t across = 0;
	int32_t upright = 0;
	double across_score = 0.0;
	double upright_score = 0.0;
	int32_t bin;

	memset(grid->across, 0, sizeof(double) * (size_t)grid->bins);
	memset(grid->upright, 0, sizeof(double) * (size_t)grid->bins);
	grid_row(grid, 0, above);
	grid_row(grid, 1, middle);
	for (y = 1; y < grid->height - 1; ++y)
	{
		grid_row(grid, y + 1, below);
		for (x = 1; x < grid->width - 1; ++x)
		{
			const int32_t gradient_x = above[x + 1] + 2 * middle[x + 1] + below[x + 1] - above[x - 1] -
			                           2 * middle[x - 1] - below[x - 1];
			const int32_t gradient_y = below[x - 1] + 2 * below[x] + below[x + 1] - above[x - 1] - 2 * above[x] -
			                           above[x + 1];
			const int32_t magnitude = abs_int(gradient_x) + abs_int(gradient_y);

			if (magnitude < 120) continue;
			if (abs_int(gradient_y) > abs_int(gradient_x))
			{
				const double distance = (double)y * cosine - (double)x * sine;

				bin = to_int32(distance + 0.5) + grid->offset;
				if (bin >= 0 && bin < grid->bins) grid->across[bin] += (double)magnitude;
				++across;
			}
			else
			{
				const double distance = (double)x * cosine + (double)y * sine;

				bin = to_int32(distance + 0.5) + grid->offset;
				if (bin >= 0 && bin < grid->bins) grid->upright[bin] += (double)magnitude;
				++upright;
			}
		}
		spare = above;
		above = middle;
		middle = below;
		below = spare;
	}
	for (bin = 0; bin < grid->bins; ++bin) across_score += grid->across[bin] * grid->across[bin];
	for (bin = 0; bin < grid->bins; ++bin) upright_score += grid->upright[bin] * grid->upright[bin];
	*across_count = across;
	*upright_count = upright;
	return across_score + upright_score;
}

void iw_auto_straighten(const iw_image* source, iw_edits* edits)
{
	edit_grid grid;
	int32_t frame_width;
	int32_t frame_height;
	int32_t across;
	int32_t upright;
	int32_t tenth;
	int32_t best = 0;
	double best_score = 0.0;

	if (source->page_count == 0) return;
	frame_width = source->pages[0].width;
	frame_height = source->pages[0].height;
	if (frame_width < 8 || frame_height < 8) return;
	grid.step = (frame_width > frame_height ? frame_width : frame_height) / 384;
	if (grid.step < 1) grid.step = 1;
	grid.width = frame_width / grid.step;
	grid.height = frame_height / grid.step;
	if (grid.width < 3 || grid.height < 3) return;
	IW_CHECK(grid.width <= EDIT_GRID_SIDE && grid.height <= EDIT_GRID_SIDE);
	grid.offset = grid.width + grid.height;
	grid.bins = 2 * grid.offset + 2;
	grid.frame = &source->pages[0];

	/* The edge points do not depend on the angle, so one scan at no tilt decides whether there are enough of them. */
	grid_sharpness(&grid, 1.0, 0.0, &across, &upright);
	if (across + upright < 64) return;

	for (tenth = -50; tenth <= 50; ++tenth)
	{
		const double angle = tenth / 10.0 * EDIT_PI / 180.0;
		const double score = grid_sharpness(&grid, cos(angle), sin(angle), &across, &upright);

		if (score <= best_score) continue;
		best_score = score;
		best = tenth;
	}
	edits->straighten = -best;
}
