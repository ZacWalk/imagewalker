/* ImageWalker 2.0's data: the one release data file of its target (src2x\CMakeLists.txt). The values are the ones 2.0
   shipped with, which tests\iw2x\release_check.c compares with this file. An entry in ops that is iw_op_none is a
   choice 2.0 does not have, or one the panes build from the data's fields themselves. */

#include "iw_release.h"
#include "iw_dlg.h"
#include "iw_edit_view.h"
#include "iw_print.h"
#include "iw_folder_pane.h"
#include "iw_frames.h"
#include "iw_modes.h"
#include "iw_splitter.h"
#include "iw_status.h"

static const iw_release release = {
	.number = 20,
	.major = 2,
	.minor = 0,
	.year = 2001,
	.name = IW_WSTR_INIT("ImageWalker 2.0"),
	.crash_name = IW_WSTR_INIT("imagewalker20"),
	.about_details = IW_WSTR_INIT("Browse thumbnails, view metadata and preview prints."),
	.about_song = IW_WSTR_INIT("\"It Wasn't Me\" by Shaggy"),
	.about_link = IW_WSTR_INIT("https://www.youtube.com/watch?v=75fyFAh29XY"),
	.mode_selector = IW_MODE_SELECTOR_TABS,
	.pane_style = IW_PANE_STYLE_FRAMED,
	.chrome = IW_CHROME_SYSTEM,
	.palette = IW_PALETTE_SYSTEM,
	.image_controls = IW_IMAGE_CONTROLS_GUTTER,
	.status_style = IW_STATUS_TWO_PARTS,
	.favourites_bar = false,
	.mode_buttons_in_toolbars = false,
	.film_strip = true,
	.info_panel = false,
	.mood_controls = false,
	.full_screen_mode = true,
	.ops =
		{
			.status_bar = iw_status_attach,
			.address_bar = iw_address_attach,
			.splitter = iw_splitter_attach,
			.side_folders = iw_folder_tree_attach,
			.side_search = iw_dlg_search_attach,
			.normal_view = iw_normal_view_attach,
			.edit_view = iw_edit_view_attach,
			.print_view = iw_print_attach,
			.mode_selector = iw_modes_tabs_attach,
			.favourites_bar = iw_op_none,
			.image_controls = iw_image_gutter_attach,
			.info_panel = iw_op_none,
			.chrome = iw_op_none,
			.mood_controls = iw_op_none,
		},
};

const iw_release* iw_release_get(void)
{
	return &release;
}
