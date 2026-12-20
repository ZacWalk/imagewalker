/* ImageWalker 2.0, 2.2 and 2.3 in C: print mode, the page renderer, the print job and the contact sheet's page (WP10).

   The print view is the release's print_view entry (iw_release_ops.h): a splitter with the page preview on the left and, on
   the right, a scroller that holds the print panel (IDD_PRINT_PANEL), which edits app.settings.print. The preview fits the page
   to the canvas by the paper's aspect, inset 10 pixels as the legacy's PrintCanvas is, and draws it at the canvas's scale. The
   paper is the default printer's printable area, as the legacy's CalcLayout measures it, or 2878 by 4123 device pixels at 360
   pixels an inch with no printer. The print job, the preview and the contact sheet all draw their pages through iw_print_page:
   the page is white, the picture fitted to its cell, the header and footer bands reserved only when shown, and under each
   picture the annotations of the print's list. The printer's DEVMODE and DEVNAMES are held for the session, as the legacy's
   CPrintFolder held them: Page Setup and the Print dialog start from them and replace them with the ones they return. The
   contact sheet is a tool (iw_tool.h) that writes its pages as image files. */

#ifndef IW_PRINT_H
#define IW_PRINT_H

#include "iw_base.h"
#include "iw_image.h"
#include "iw_settings.h"
#include "iw_sys.h"
#include "iw_work.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

struct iw_item;

/* The print view's attach entry (iw_release_ops.h): creates its windows under the frame and registers IW_VIEW_PRINT. Returns
   IW_FAILED when a window class could not be made. */
iw_status iw_print_attach(HWND frame);

/* The page geometry for a printer's page of width x height device pixels at dpi, with the settings' margins, fitting cells and
   bands: the rectangles the page and its pictures take, as ViewPrintFolder's CalcLayout computes them. Pure, so the tests can
   check the geometry for given DEVMODE cases without a printer. The page count is written to pages. False when the layout
   cannot fit one picture (the legacy's 10-pixel minimum cell). */
bool iw_print_layout(const iw_print_settings* print, int32_t page_width, int32_t page_height, int32_t dpi_x,
                     int32_t dpi_y, int32_t item_count, RECT* page, RECT* body, uint32_t* pages, RECT* cell);

/* The pictures the print takes: every picture of the folder (one the program decoded), or only the selected ones. */
uint32_t iw_print_picture_count(bool selected_only);
/* The pages a print of the folder's pictures takes on a page of width x height device pixels at dpi (0 when the layout cannot
   fit one picture). */
uint32_t iw_print_page_count(const iw_print_settings* print, bool selected_only, int32_t width, int32_t height,
                             int32_t dpi_x, int32_t dpi_y);

/* The text under a picture, as the print draws it: the values of the list's properties, one per entry in order, each taken from
   the item at item_index and, for the title, description, object name and camera values, from image (the loaded picture, or
   null when there is none, which leaves those values out). An empty value is left out, and the values are joined with CRLF. The
   text is copied into a. False when there is no item at item_index. */
bool iw_print_item_text(iw_arena* a, size_t item_index, const iw_image* image, const iw_dword_list* list,
                        iw_wstring* out);

/* One page as the print, the preview and the contact sheet lay it out: its size and dpi, the extents inside its margins, the cell
   of each picture and the bands, and the two fonts. iw_print_page_begin makes it and iw_print_page_end frees it. */
typedef struct iw_print_page
{
	const iw_print_settings* print;
	int32_t width; /* the page's size in device pixels */
	int32_t height;
	int32_t dpi_x;
	int32_t dpi_y;
	RECT extents;    /* inside the margins: the bands and the cells are laid out in it */
	int32_t cell_cx; /* one cell, the section of the grid */
	int32_t cell_cy;
	int32_t thumb_cx; /* the picture's box in a cell: the cell less the padding on each side */
	int32_t thumb_cy;
	int32_t padding;
	int32_t header_height;
	int32_t footer_height;
	int32_t columns;
	uint32_t per_page; /* the cells of a page */
	uint32_t pages;    /* the pages the pictures take: 1 when there are none */
	uint32_t pictures; /* the pictures the page set takes */
	HFONT title;
	HFONT body;
	iw_arena scratch; /* the rotated and scaled copies of a cell: restored after each cell */
} iw_print_page;

/* Makes the page geometry for a width x height page at dpi, for the pictures of the folder (only the selected ones when
   selected_only). False when the layout cannot fit one picture. Free it with iw_print_page_end. */
bool iw_print_page_begin(iw_print_page* page, const iw_print_settings* print, int32_t width, int32_t height,
                         int32_t dpi_x, int32_t dpi_y, bool selected_only);
void iw_print_page_end(iw_print_page* page);
/* Fills the page white, and the extents with the print's background when it is not white (the legacy's PrintPage). */
void iw_print_page_background(HDC dc, const iw_print_page* page);
/* The header and the footer, with the page's number (page_index from 0, of page_count) when the settings show it. */
void iw_print_page_bands(HDC dc, const iw_print_page* page, uint32_t page_index, uint32_t page_count);
/* Draws one cell: the picture fitted to the cell's box (image, or none when it is null), and under it the annotations of item.
   The rotation and the scaling of the picture are done in the page's scratch, so image is not changed. */
void iw_print_page_cell(HDC dc, iw_print_page* page, uint32_t cell, const struct iw_item* item, const iw_image* image,
                        iw_progress progress);

/* Draws one page of the folder's pictures on dc, from the origin, in width x height device pixels: the background, the cells of
   the page's grid, and the header and footer bands. preview draws each picture from the folder's thumbnail; otherwise each
   picture is loaded whole. A picture that cannot be loaded returns IW_FAILED with its text in error (a cancel returns
   IW_CANCELLED). error may be null. */
iw_status iw_print_draw_page(HDC dc, const iw_print_settings* print, bool selected_only, int32_t width, int32_t height,
                             int32_t dpi_x, int32_t dpi_y, uint32_t page_index, bool preview, iw_progress progress,
                             iw_error* error);
/* The Print command: the printer dialog with the page range of the print, then the pages the range takes, with the progress
   dialog titled "Printing". */
void iw_print_job_run(HWND owner);
/* The Page Setup command: the printer's page setup, which sets the margins and the orientation of the print settings. */
void iw_print_page_setup(HWND owner);

#ifdef __cplusplus
}
#endif

#endif
