/* ImageWalker 2.3's data: the one release data file of its target (src2x\CMakeLists.txt). The values are the ones 2.3
   shipped with, which tests\iw2x\release_check.c compares with this file. An entry in ops that is iw_op_none is a
   choice 2.3 does not have, or one the panes build from the data's fields themselves. */

#include "iw_release.h"
#include "iw_dlg.h"
#include "iw_edit_view.h"
#include "iw_print.h"
#include "iw_folder_pane.h"
#include "iw_splitter.h"
#include "iw_status.h"
#include "iw_skin.h"

static const iw_release release = {
	.number = 23,
	.major = 2,
	.minor = 3,
	.year = 2006,
	.name = IW_WSTR_INIT("ImageWalker 2.3"),
	.crash_name = IW_WSTR_INIT("imagewalker23"),
	.about_details = IW_WSTR_INIT(
		"View image metadata, turn photos upright using EXIF and resize images in "
		"batches."),
	.about_song = IW_WSTR_INIT("\"Crazy\" by Gnarls Barkley"),
	.about_link = IW_WSTR_INIT("https://www.youtube.com/watch?v=-N4jf6rtyuw"),
	.mode_selector = IW_MODE_SELECTOR_BUTTONS,
	.pane_style = IW_PANE_STYLE_BORDERLESS,
	.chrome = IW_CHROME_BLACK_SKIN,
	.palette = IW_PALETTE_MOOD,
	.image_controls = IW_IMAGE_CONTROLS_STRIP,
	.status_style = IW_STATUS_SKINNED_THREE_PARTS,
	.favourites_bar = false,
	.mode_buttons_in_toolbars = true,
	.film_strip = false,
	.info_panel = true,
	.mood_controls = true,
	.full_screen_mode = false,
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
			.mode_selector = iw_op_none,
			.favourites_bar = iw_op_none,
			.image_controls = iw_op_none,
			.info_panel = iw_op_none,
			.chrome = iw_skin_attach,
			.mood_controls = iw_op_none,
		},
};

const iw_release* iw_release_get(void)
{
	return &release;
}
