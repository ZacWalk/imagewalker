/* ImageWalker 2.0, 2.2 and 2.3 in C: resampling a page to a new size (WP4).

   iw_scale_page is the legacy's IW::Scale. Index 0 draws the page through the render path (iw_render_to_page), as the
   legacy's IW::Scale without a filter does. Index k from 1 runs the kernel filters[k - 1] of Legacy.h's "Filter Functions":
   each output column and row gets the source positions that bracket it, with 16.16 weights normalised to sum to one. The
   horizontal pass fills a temporary row set, the vertical pass sums it, and every sum is taken per byte in the integer
   arithmetic the legacy uses, so the output is the same byte for byte. */

#include "iw_image.h"

#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* The double M_PI of the legacy build, spelt out so the kernels do the same arithmetic in the same order. */
#define IW_SCALE_PI 3.14159265358979323846

typedef double (*iw_kernel_fn)(double x, double support);

typedef struct iw_kernel
{
	iw_kernel_fn fn;
	double support;
} iw_kernel;

/* One source position for one output position: the position (already scaled by the pass's row stride) and its 16.16
   weight. The legacy's ImageContrib. */
typedef struct iw_contrib
{
	int32_t pixel;
	int32_t weight;
} iw_contrib;

static const double iw_mitchell_b = (1.0 / 3.0);
static const double iw_mitchell_c = (1.0 / 3.0);

static double iw_sinc(double x)
{
	if (x == 0.0) return 1.0;
	return sin(IW_SCALE_PI * x) / (IW_SCALE_PI * x);
}

static double iw_bessel_j1(double x)
{
	double p;
	double q;
	int i;
	static const double pone[] = {0.581199354001606143928050809e+21,  -0.6672106568924916298020941484e+20,
	                              0.2316433580634002297931815435e+19, -0.3588817569910106050743641413e+17,
	                              0.2908795263834775409737601689e+15, -0.1322983480332126453125473247e+13,
	                              0.3413234182301700539091292655e+10, -0.4695753530642995859767162166e+7,
	                              0.270112271089232341485679099e+4};
	static const double qone[] =
		{0.11623987080032122878585294e+22,   0.1185770712190320999837113348e+20, 0.6092061398917521746105196863e+17,
	     0.2081661221307607351240184229e+15, 0.5243710262167649715406728642e+12, 0.1013863514358673989967045588e+10,
	     0.1501793594998585505921097578e+7,  0.1606931573481487801970916749e+4,  0.1e+1};

	p = pone[8];
	q = qone[8];
	for (i = 7; i >= 0; i--)
	{
		p = p * x * x + pone[i];
		q = q * x * x + qone[i];
	}
	return p / q;
}

static double iw_bessel_p1(double x)
{
	double p;
	double q;
	int i;
	static const double pone[] = {0.352246649133679798341724373e+5, 0.62758845247161281269005675e+5,
	                              0.313539631109159574238669888e+5, 0.49854832060594338434500455e+4,
	                              0.2111529182853962382105718e+3,   0.12571716929145341558495e+1};
	static const double qone[] = {0.352246649133679798068390431e+5, 0.626943469593560511888833731e+5,
	                              0.312404063819041039923015703e+5, 0.4930396490181088979386097e+4,
	                              0.2030775189134759322293574e+3,   0.1e+1};

	p = pone[5];
	q = qone[5];
	for (i = 4; i >= 0; i--)
	{
		p = p * (8.0 / x) * (8.0 / x) + pone[i];
		q = q * (8.0 / x) * (8.0 / x) + qone[i];
	}
	return p / q;
}

static double iw_bessel_q1(double x)
{
	double p;
	double q;
	int i;
	static const double pone[] = {0.3511751914303552822533318e+3, 0.7210391804904475039280863e+3,
	                              0.4259873011654442389886993e+3, 0.831898957673850827325226e+2,
	                              0.45681716295512267064405e+1,   0.3532840052740123642735e-1};
	static const double qone[] = {0.74917374171809127714519505e+4, 0.154141773392650970499848051e+5,
	                              0.91522317015169922705904727e+4, 0.18111867005523513506724158e+4,
	                              0.1038187585462133728776636e+3,  0.1e+1};

	p = pone[5];
	q = qone[5];
	for (i = 4; i >= 0; i--)
	{
		p = p * (8.0 / x) * (8.0 / x) + pone[i];
		q = q * (8.0 / x) * (8.0 / x) + qone[i];
	}
	return p / q;
}

static double iw_bessel_order_one(double x)
{
	double p;
	double q;

	if (x == 0.0) return 0.0;
	p = x;
	if (x < 0.0) x = -x;
	if (x < 8.0) return p * iw_bessel_j1(x);
	q = sqrt(2.0 / (IW_SCALE_PI * x)) * (iw_bessel_p1(x) * (1.0 / sqrt(2.0) * (sin(x) - cos(x))) -
	                                     8.0 / x * iw_bessel_q1(x) * (-1.0 / sqrt(2.0) * (sin(x) + cos(x))));
	if (p < 0.0) q = -q;
	return q;
}

static double iw_kernel_bessel(double x, double support)
{
	(void)support;
	if (x == 0.0) return IW_SCALE_PI / 4.0;
	return iw_bessel_order_one(IW_SCALE_PI * x) / (2.0 * x);
}

static double iw_kernel_sinc(double x, double support)
{
	(void)support;
	return iw_sinc(x);
}

static double iw_kernel_blackman(double x, double support)
{
	(void)support;
	return 0.42 + 0.5 * cos(IW_SCALE_PI * x) + 0.08 * cos(2 * IW_SCALE_PI * x);
}

static double iw_kernel_blackman_bessel(double x, double support)
{
	return iw_kernel_blackman(x / support, support) * iw_kernel_bessel(x, support);
}

static double iw_kernel_blackman_sinc(double x, double support)
{
	return iw_kernel_blackman(x / support, support) * iw_kernel_sinc(x, support);
}

static double iw_kernel_box(double x, double support)
{
	(void)support;
	if (x < -0.5) return 0.0;
	if (x < 0.5) return 1.0;
	return 0.0;
}

static double iw_kernel_triangle(double x, double support)
{
	(void)support;
	if (x < -1.0) return 0.0;
	if (x < 0.0) return 1.0 + x;
	if (x < 1.0) return 1.0 - x;
	return 0.0;
}

static double iw_kernel_hanning(double x, double support)
{
	(void)support;
	return 0.5 + 0.5 * cos(IW_SCALE_PI * x);
}

static double iw_kernel_hamming(double x, double support)
{
	(void)support;
	return 0.54 + 0.46 * cos(IW_SCALE_PI * x);
}

static double iw_kernel_hermite(double x, double support)
{
	(void)support;
	if (x < -1.0) return 0.0;
	if (x < 0.0) return (2.0 * (-x) - 3.0) * (-x) * (-x) + 1.0;
	if (x < 1.0) return (2.0 * x - 3.0) * x * x + 1.0;
	return 0.0;
}

static double iw_kernel_lanczos(double x, double support)
{
	(void)support;
	if (x < -3.0) return 0.0;
	if (x < 0.0) return iw_sinc(-x) * iw_sinc(-x / 3.0);
	if (x < 3.0) return iw_sinc(x) * iw_sinc(x / 3.0);
	return 0.0;
}

static double iw_kernel_mitchell(double x, double support)
{
	const double b = iw_mitchell_b;
	const double c = iw_mitchell_c;
	const double p0 = ((6.0 - 2.0 * b) / 6.0);
	const double p2 = ((-18.0 + 12.0 * b + 6.0 * c) / 6.0);
	const double p3 = ((12.0 - 9.0 * b - 6.0 * c) / 6.0);
	const double q0 = ((8.0 * b + 24.0 * c) / 6.0);
	const double q1 = ((-12.0 * b - 48.0 * c) / 6.0);
	const double q2 = ((6.0 * b + 30.0 * c) / 6.0);
	const double q3 = ((-1.0 * b - 6.0 * c) / 6.0);

	(void)support;
	if (x < -2.0) return 0.0;
	if (x < -1.0) return q0 - x * (q1 - x * (q2 - x * q3));
	if (x < 0.0) return p0 + x * x * (p2 - x * p3);
	if (x < 1.0) return p0 + x * x * (p2 + x * p3);
	if (x < 2.0) return q0 + x * (q1 + x * (q2 + x * q3));
	return 0.0;
}

static double iw_kernel_gaussian(double x, double support)
{
	(void)support;
	return exp(-2.0 * x * x) * sqrt(2.0 / IW_SCALE_PI);
}

static double iw_kernel_quadratic(double x, double support)
{
	(void)support;
	if (x < -1.5) return 0.0;
	if (x < -0.5) return 0.5 * (x + 1.5) * (x + 1.5);
	if (x < 0.5) return 0.75 - x * x;
	if (x < 1.5) return 0.5 * (x - 1.5) * (x - 1.5);
	return 0.0;
}

static double iw_kernel_cubic(double x, double support)
{
	(void)support;
	if (x < -2.0) return 0.0;
	if (x < -1.0) return (2.0 + x) * (2.0 + x) * (2.0 + x) / 6.0;
	if (x < 0.0) return (4.0 + x * x * (-6.0 - 3.0 * x)) / 6.0;
	if (x < 1.0) return (4.0 + x * x * (-6.0 + 3.0 * x)) / 6.0;
	if (x < 2.0) return (2.0 - x) * (2.0 - x) * (2.0 - x) / 6.0;
	return 0.0;
}

static double iw_kernel_catrom(double x, double support)
{
	(void)support;
	if (x < -2.0) return 0.0;
	if (x < -1.0) return 0.5 * (4.0 + x * (8.0 + x * (5.0 + x)));
	if (x < 0.0) return 0.5 * (2.0 + x * x * (-5.0 - 3.0 * x));
	if (x < 1.0) return 0.5 * (2.0 + x * x * (-5.0 + 3.0 * x));
	if (x < 2.0) return 0.5 * (4.0 + x * (-8.0 + x * (5.0 - x)));
	return 0.0;
}

/* The legacy's filters[] table: the kernel and its support for resize combo index 1 onwards (index k is entry k - 1). */
static const iw_kernel iw_kernels[] = {
	{iw_kernel_box, 0.0},           {iw_kernel_box, 1.0},      {iw_kernel_box, 0.5},
	{iw_kernel_triangle, 1.0},      {iw_kernel_hermite, 1.0},  {iw_kernel_hanning, 1.0},
	{iw_kernel_hamming, 1.0},       {iw_kernel_blackman, 1.0}, {iw_kernel_gaussian, 1.25},
	{iw_kernel_quadratic, 1.5},     {iw_kernel_cubic, 2.0},    {iw_kernel_catrom, 2.0},
	{iw_kernel_mitchell, 2.0},      {iw_kernel_lanczos, 3.0},  {iw_kernel_blackman_bessel, 3.2383},
	{iw_kernel_blackman_sinc, 4.0},
};

#define IW_SCALE_KERNEL_COUNT ((int)(sizeof iw_kernels / sizeof iw_kernels[0]))

/* ScaleBufferCount: count items of item_size bytes when the count is positive and within a page's byte limit. */
static bool iw_scale_count_ok(int32_t width, int32_t height, size_t item_size)
{
	uint64_t size;

	if (width <= 0 || height <= 0) return false;
	size = (uint64_t)width * (uint64_t)height;
	return size <= (uint64_t)IW_PAGE_MAX_BYTES / item_size;
}

/* One axis of contributions, for the legacy's horizontal (stride 1) or vertical (stride = the row length) pass. A
   downscaled axis widens the kernel by the scale and divides the weights by it, as the legacy does; an upscaled one
   samples the kernel directly. A zero sum for an output position fails the whole scale, as it does in the legacy. */
static iw_status iw_scale_axis(int32_t out_count, int32_t in_count, double scale, double support, iw_kernel_fn fn,
                               int32_t contrib_width, int32_t pixel_stride, int32_t* counts, iw_contrib* contribs,
                               const iw_progress* progress)
{
	const bool shrink = scale < 1.0;
	const double width = support / scale;
	const double inv_scale = 1.0 / scale;
	const int32_t round_fix = (out_count / in_count) >> 1;
	int32_t i;

	for (i = 0; i < out_count; ++i)
	{
		const double center = (double)(i - round_fix) / scale;
		const double reach = shrink ? width : support;
		const int32_t left = (int32_t)ceil(center - reach);
		const int32_t right = (int32_t)floor(center + reach);
		uint32_t total = 0;
		int32_t j;

		counts[i] = 0;
		for (j = left; j <= right; ++j)
		{
			const double offset = center - (double)j;
			const int32_t k = counts[i]++ + i * contrib_width;
			double weight;
			int32_t clamped = j < 0 ? 0 : j > in_count - 1 ? in_count - 1 : j;

			if (shrink) weight = fn(offset / inv_scale, support) / inv_scale;
			else weight = fn(offset, support);
			contribs[k].pixel = clamped * pixel_stride;
			contribs[k].weight = iw_double_to_fixed(weight);
			total += (uint32_t)contribs[k].weight;
		}

		if (total == 0) return IW_FAILED;
		for (j = 0; j < counts[i]; ++j)
		{
			const int32_t k = j + i * contrib_width;
			contribs[k].weight = iw_fixed_div(contribs[k].weight, (int32_t)total);
		}

		if (iw_progress_cancelled(progress)) return IW_CANCELLED;
	}
	return IW_OK;
}

static void iw_scale_copy_info(iw_page* out, const iw_page* source)
{
	out->flags = source->flags;
	out->background = source->background;
	out->transparent = source->transparent;
	out->time_delay_ms = source->time_delay_ms;
}

static void iw_scale_fail(iw_error* error, iw_status status, const char* text)
{
	iw_error_set(error, status, text);
}

iw_status iw_scale_page(const iw_page* source, int32_t width, int32_t height, int32_t filter_index, iw_arena* arena,
                        iw_page* out, iw_progress progress, iw_error* error)
{
	const bool alpha = iw_page_has_source_alpha(source);
	const iw_pixel_format format = alpha ? IW_PF_32_ALPHA : IW_PF_24;
	const int32_t in_width = source->width;
	const int32_t in_height = source->height;
	iw_status status;
	iw_arena_mark mark;
	iw_kernel kernel;
	double scale_x;
	double scale_y;
	double support;
	double contribution_width;
	int32_t contrib_width;
	int32_t* counts_x;
	int32_t* counts_y;
	iw_contrib* contribs_x;
	iw_contrib* contribs_y;
	uint32_t* temp;
	uint32_t* line;
	int32_t x;
	int32_t y;
	uint32_t done = 0;
	const uint32_t total = (uint32_t)in_height + (uint32_t)height;

	if (source == NULL || arena == NULL || out == NULL || width <= 0 || height <= 0 || in_width <= 0 ||
	    in_height <= 0 || !iw_scale_count_ok(width, height, sizeof(uint32_t)))
	{
		iw_scale_fail(error, IW_FAILED, "Invalid or excessive image scaling dimensions.");
		return IW_FAILED;
	}

	status = iw_page_alloc(arena, format, 0, 0, width, height, out);
	if (status != IW_OK)
	{
		iw_scale_fail(error, status, "The image scaling buffers exceed the memory limit.");
		return status;
	}
	iw_scale_copy_info(out, source);

	if (filter_index <= 0)
	{
		status = iw_render_to_page(out, source, (RECT){0, 0, width, height}, (RECT){0, 0, in_width, in_height}, arena);
		if (status != IW_OK) iw_scale_fail(error, status, "The image scaling buffers exceed the memory limit.");
		return status;
	}

	kernel = iw_kernels[filter_index - 1 < IW_SCALE_KERNEL_COUNT ? filter_index - 1 : 0];
	support = kernel.support < 0.5 ? 0.5 : kernel.support;
	scale_x = (double)width / (double)in_width;
	scale_y = (double)height / (double)in_height;

	/* The widest contribution list either pass needs, as the legacy sizes it. */
	{
		const double x_reach = (scale_x < 1.0 ? support / scale_x : support) * 2.0 + 3.0;
		const double y_reach = (scale_y < 1.0 ? support / scale_y : support) * 2.0 + 3.0;
		contribution_width = (x_reach < y_reach) ? y_reach : x_reach;
	}
	if (!isfinite(contribution_width) || contribution_width >= INT_MAX)
	{
		iw_scale_fail(error, IW_FAILED, "The image scaling filter exceeds the memory limit.");
		return IW_FAILED;
	}
	contrib_width = (int32_t)ceil(contribution_width);

	if (!iw_scale_count_ok(width, in_height, sizeof(uint32_t)) ||
	    !iw_scale_count_ok(width, contrib_width, sizeof(iw_contrib)) ||
	    !iw_scale_count_ok(height, contrib_width, sizeof(iw_contrib)))
	{
		iw_scale_fail(error, IW_FAILED, "The image scaling buffers exceed the memory limit.");
		return IW_FAILED;
	}

	mark = iw_arena_save(arena);
	counts_x = (int32_t*)iw_arena_array(arena, (size_t)width, sizeof(int32_t), _Alignof(int32_t));
	counts_y = (int32_t*)iw_arena_array(arena, (size_t)height, sizeof(int32_t), _Alignof(int32_t));
	contribs_x = (iw_contrib*)iw_arena_array(arena, (size_t)width * (size_t)contrib_width, sizeof(iw_contrib),
	                                         _Alignof(iw_contrib));
	contribs_y = (iw_contrib*)iw_arena_array(arena, (size_t)height * (size_t)contrib_width, sizeof(iw_contrib),
	                                         _Alignof(iw_contrib));
	temp = (uint32_t*)iw_arena_array(arena, (size_t)width * (size_t)in_height, sizeof(uint32_t), 4);
	line = (uint32_t*)iw_arena_array(arena, (size_t)(in_width > width ? in_width : width), sizeof(uint32_t), 4);
	if (counts_x == NULL || counts_y == NULL || contribs_x == NULL || contribs_y == NULL || temp == NULL ||
	    line == NULL)
	{
		iw_arena_restore(arena, mark);
		iw_scale_fail(error, IW_RESOURCE_LIMIT, "The image scaling buffers exceed the memory limit.");
		return IW_RESOURCE_LIMIT;
	}

	status = iw_scale_axis(width, in_width, scale_x, support, kernel.fn, contrib_width, 1, counts_x, contribs_x, NULL);
	if (status == IW_OK)
	{
		status = iw_scale_axis(height, in_height, scale_y, support, kernel.fn, contrib_width, width, counts_y,
		                       contribs_y, &progress);
	}
	if (status != IW_OK)
	{
		iw_arena_restore(arena, mark);
		if (status == IW_FAILED) iw_scale_fail(error, IW_FAILED, "");
		return status;
	}

	/* The horizontal pass: each source row becomes width sums, one per output column, stored as words in temp. */
	for (y = 0; y < in_height; ++y)
	{
		int32_t column;

		if (alpha)
		{
			iw_page_read_straight_line(source, y, 0, in_width, line);
			for (x = 0; x < in_width; ++x) line[x] = iw_premultiply(line[x]);
		}
		else
		{
			iw_page_render_line(source, y, 0, in_width, line);
			for (x = 0; x < in_width; ++x) line[x] |= 0xFF000000u;
		}

		for (column = 0; column < width; ++column)
		{
			int64_t r = 0;
			int64_t g = 0;
			int64_t b = 0;
			int64_t a = 0;
			int32_t i;

			for (i = 0; i < counts_x[column]; ++i)
			{
				const iw_contrib* contrib = &contribs_x[i + column * contrib_width];
				const uint32_t color = line[contrib->pixel];
				const int64_t weight = contrib->weight;

				r += weight * iw_b0(color);
				g += weight * iw_b1(color);
				b += weight * iw_b2(color);
				a += weight * iw_b3(color);
			}
			temp[(size_t)y * (size_t)width + (size_t)column] = iw_saturate_word(iw_fixed_to_int((int32_t)r),
			                                                                    iw_fixed_to_int((int32_t)g),
			                                                                    iw_fixed_to_int((int32_t)b),
			                                                                    iw_fixed_to_int((int32_t)a));
		}

		++done;
		iw_progress_report(&progress, done, total);
		if (iw_progress_cancelled(&progress))
		{
			iw_arena_restore(arena, mark);
			return IW_CANCELLED;
		}
	}

	/* The vertical pass: each output row sums the temp rows that bracket it, unpremultiplied when the source has alpha. */
	for (y = 0; y < height; ++y)
	{
		for (x = 0; x < width; ++x)
		{
			int64_t r = 0;
			int64_t g = 0;
			int64_t b = 0;
			int64_t a = 0;
			int32_t i;
			uint32_t word;

			for (i = 0; i < counts_y[y]; ++i)
			{
				const iw_contrib* contrib = &contribs_y[i + y * contrib_width];
				const uint32_t color = temp[contrib->pixel + x];
				const int64_t weight = contrib->weight;

				r += weight * iw_b0(color);
				g += weight * iw_b1(color);
				b += weight * iw_b2(color);
				a += weight * iw_b3(color);
			}
			word = iw_saturate_word(iw_fixed_to_int((int32_t)r), iw_fixed_to_int((int32_t)g),
			                        iw_fixed_to_int((int32_t)b), iw_fixed_to_int((int32_t)a));
			line[x] = alpha ? iw_unpremultiply_fixed(word) : word;
		}
		iw_page_set_line(out, y, 0, width, line);

		++done;
		iw_progress_report(&progress, done, total);
		if (iw_progress_cancelled(&progress))
		{
			iw_arena_restore(arena, mark);
			return IW_CANCELLED;
		}
	}

	iw_arena_restore(arena, mark);
	return IW_OK;
}
