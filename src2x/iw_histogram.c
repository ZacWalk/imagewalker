/* ImageWalker 2.0, 2.2 and 2.3 in C: the histogram of a picture (WP4).

   This is the legacy's IW::Image::GetHistogram with Histogram::AddColor and CalcMax (Legacy.h about 1494-1515,
   Imaging.h about 751-800). Each row is read as RenderLine reads it, so the alpha bytes are composited away before they
   are counted. */

#include "iw_image.h"

#include <string.h>

/* Pixels are read in runs of this many, so no buffer is sized by the picture. */
#define IW_HISTOGRAM_RUN 256

void iw_image_histogram(const iw_image* image, iw_histogram* out)
{
	uint32_t word[IW_HISTOGRAM_RUN];
	uint32_t page_index;
	uint32_t c;
	uint32_t i;
	int32_t y;
	int32_t x0;

	memset(out, 0, sizeof *out);
	for (page_index = 0; page_index < image->page_count; ++page_index)
	{
		const iw_page* page = &image->pages[page_index];

		for (y = 0; y < page->height; ++y)
		{
			for (x0 = 0; x0 < page->width; x0 += IW_HISTOGRAM_RUN)
			{
				const int32_t n = page->width - x0 < IW_HISTOGRAM_RUN ? page->width - x0 : IW_HISTOGRAM_RUN;
				int32_t k;

				iw_page_render_line(page, y, x0, n, word);
				for (k = 0; k < n; ++k)
				{
					out->count[0][iw_b0(word[k])]++;
					out->count[1][iw_b1(word[k])]++;
					out->count[2][iw_b2(word[k])]++;
				}
			}
		}
	}

	for (c = 0; c < 3; ++c)
	{
		for (i = 0; i < 256; ++i)
		{
			if (out->count[c][i] > out->max) out->max = out->count[c][i];
		}
	}
}
