/* The unit check of one release's data: the values that release shipped with, and its About box's sentence, song and
   link, for the release this executable is built for (IW_CHECK_RELEASE: 20, 22 or 23), compared field by field with
   the data its release file defines. Every entry of the release's table of operations must also be set. Prints one
   line per mismatch; the exit code is their number. */

#include "iw_release.h"

#include <stdio.h>

#ifndef IW_CHECK_RELEASE
#error "IW_CHECK_RELEASE names the release under test: 20, 22 or 23"
#endif

typedef struct iw_expected_release
{
	uint32_t number;
	uint32_t major;
	uint32_t minor;
	uint32_t year;
	const wchar_t* name;
	const wchar_t* crash_name;
	const wchar_t* about_details;
	const wchar_t* about_song;
	const wchar_t* about_link;
	iw_mode_selector mode_selector;
	iw_pane_style pane_style;
	iw_chrome chrome;
	iw_palette palette;
	iw_image_controls image_controls;
	iw_status_style status_style;
	bool favourites_bar;
	bool mode_buttons_in_toolbars;
	bool film_strip;
	bool info_panel;
	bool mood_controls;
	bool full_screen_mode;
} iw_expected_release;

/* The values each release shipped with, and the About box's sentence, song and link. */
static const iw_expected_release expected[] = {
	{20,
     2,
     0,
     2001,
     L"ImageWalker 2.0",
     L"imagewalker20",
     L"Browse thumbnails, view metadata and preview prints.",
     L"\"It Wasn't Me\" by Shaggy",
     L"https://www.youtube.com/watch?v=75fyFAh29XY",
     IW_MODE_SELECTOR_TABS,
     IW_PANE_STYLE_FRAMED,
     IW_CHROME_SYSTEM,
     IW_PALETTE_SYSTEM,
     IW_IMAGE_CONTROLS_GUTTER,
     IW_STATUS_TWO_PARTS,
     false,
     false,
     true,
     false,
     false,
     true},
	{22,
     2,
     2,
     2003,
     L"ImageWalker 2.2",
     L"imagewalker22",
     L"Browse folders from the Favourites pane, edit images and lay out prints and contact sheets in Print mode.",
     L"\"Where Is the Love?\" by The Black Eyed Peas",
     L"https://www.youtube.com/watch?v=WpYeekQkAdc",
     IW_MODE_SELECTOR_BAR,
     IW_PANE_STYLE_FRAMED,
     IW_CHROME_SYSTEM,
     IW_PALETTE_SYSTEM,
     IW_IMAGE_CONTROLS_GUTTER,
     IW_STATUS_TWO_PARTS,
     true,
     false,
     true,
     false,
     false,
     true},
	{23,
     2,
     3,
     2006,
     L"ImageWalker 2.3",
     L"imagewalker23",
     L"View image metadata, turn photos upright using EXIF and resize images in batches.",
     L"\"Crazy\" by Gnarls Barkley",
     L"https://www.youtube.com/watch?v=-N4jf6rtyuw",
     IW_MODE_SELECTOR_BUTTONS,
     IW_PANE_STYLE_BORDERLESS,
     IW_CHROME_BLACK_SKIN,
     IW_PALETTE_MOOD,
     IW_IMAGE_CONTROLS_STRIP,
     IW_STATUS_SKINNED_THREE_PARTS,
     false,
     true,
     false,
     true,
     true,
     false},
};

static int mismatches;

static void iw_check_text(const char* field, const wchar_t* want, iw_wstring got)
{
	if (!iw_wstring_eq(got, iw_wstring_cstr(want)))
	{
		printf("release %d: %s differs\n", IW_CHECK_RELEASE, field);
		mismatches++;
	}
}

static void iw_check_flag(const char* field, bool want, bool got)
{
	if (want != got)
	{
		printf("release %d: %s differs\n", IW_CHECK_RELEASE, field);
		mismatches++;
	}
}

static void iw_check_number(const char* field, uint32_t want, uint32_t got)
{
	if (want != got)
	{
		printf("release %d: %s differs (%u, want %u)\n", IW_CHECK_RELEASE, field, (unsigned)got, (unsigned)want);
		mismatches++;
	}
}

int main(void)
{
	const iw_release* r = iw_release_get();
	const iw_expected_release* e = NULL;
	for (size_t i = 0; i < sizeof expected / sizeof expected[0]; ++i)
	{
		if (expected[i].number == IW_CHECK_RELEASE) e = &expected[i];
	}
	if (e == NULL)
	{
		printf("release %d: no expected values\n", IW_CHECK_RELEASE);
		return 1;
	}

	iw_check_number("number", e->number, r->number);
	iw_check_number("major", e->major, r->major);
	iw_check_number("minor", e->minor, r->minor);
	iw_check_number("year", e->year, r->year);
	iw_check_text("name", e->name, r->name);
	iw_check_text("crash_name", e->crash_name, r->crash_name);
	iw_check_text("about_details", e->about_details, r->about_details);
	iw_check_text("about_song", e->about_song, r->about_song);
	iw_check_text("about_link", e->about_link, r->about_link);
	iw_check_number("mode_selector", e->mode_selector, r->mode_selector);
	iw_check_number("pane_style", e->pane_style, r->pane_style);
	iw_check_number("chrome", e->chrome, r->chrome);
	iw_check_number("palette", e->palette, r->palette);
	iw_check_number("image_controls", e->image_controls, r->image_controls);
	iw_check_number("status_style", e->status_style, r->status_style);
	iw_check_flag("favourites_bar", e->favourites_bar, r->favourites_bar);
	iw_check_flag("mode_buttons_in_toolbars", e->mode_buttons_in_toolbars, r->mode_buttons_in_toolbars);
	iw_check_flag("film_strip", e->film_strip, r->film_strip);
	iw_check_flag("info_panel", e->info_panel, r->info_panel);
	iw_check_flag("mood_controls", e->mood_controls, r->mood_controls);
	iw_check_flag("full_screen_mode", e->full_screen_mode, r->full_screen_mode);

	if (r->ops.mode_selector == NULL || r->ops.favourites_bar == NULL || r->ops.image_controls == NULL ||
	    r->ops.info_panel == NULL || r->ops.chrome == NULL || r->ops.mood_controls == NULL)
	{
		printf("release %d: an operations entry is not set\n", IW_CHECK_RELEASE);
		mismatches++;
	}

	if (mismatches == 0) printf("release %d matches the values it shipped with\n", IW_CHECK_RELEASE);
	return mismatches;
}
