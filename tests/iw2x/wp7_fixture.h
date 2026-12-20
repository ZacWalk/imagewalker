/* WP7 in-app tests: the fixture the frame, menu and key checks share. A check that needs the frame opens it hidden, as /test
   runs it (app.testing keeps every window the frame makes off the screen), and destroys it before it returns. The goldens are
   the legacy releases' dumps, read from IW2X_GOLDEN_DIR/frame for the running release (20, 22 or 23). */

#ifndef WP7_FIXTURE_H
#define WP7_FIXTURE_H

#include "iw_app.h"
#include "iw_test.h"
#include "iw_ui.h"

#include "wp6_golden_text.h"

#include <stdio.h>
#include <string.h>

#include <windows.h>

#ifndef IW2X_GOLDEN_DIR
#define IW2X_GOLDEN_DIR "tests/golden/iw2x"
#endif

/* The largest golden read: the legacy menu dump is about 8 KB. */
#define WP7_GOLDEN_BYTES (64 * 1024)

/* Reads IW2X_GOLDEN_DIR/frame/<stem>-<release number>.txt for the running release. */
static inline bool wp7_golden_read(const char* stem, char* text, size_t capacity, size_t* length)
{
	char narrow[MAX_PATH];
	wchar_t wide[MAX_PATH];
	(void)snprintf(narrow, sizeof narrow, "%s/frame/%s-%u.txt", IW2X_GOLDEN_DIR, stem, (unsigned)app.rel->number);
	if (MultiByteToWideChar(CP_UTF8, 0, narrow, -1, wide, MAX_PATH) == 0) return false;
	return wp6_read_file(wide, text, capacity, length);
}

/* Creates the main window, hidden, and sets its mode to Normal: the settings may have started the frame in another mode. */
static inline bool wp7_frame_open(void)
{
	iw_args args;
	memset(&args, 0, sizeof args);
	if (iw_frame_create(&args) != IW_OK) return false;
	iw_frame_set_mode(IW_MODE_NORMAL);
	return app.ui.main != NULL;
}

/* Hexadecimal digits in lower or upper case, with no prefix. False for anything else. */
static inline bool wp7_hex(wp6_text text, uint32_t* value)
{
	size_t i;
	if (text.len == 0) return false;
	*value = 0;
	for (i = 0; i < text.len; ++i)
	{
		const char c = text.p[i];
		uint32_t digit;
		if (c >= '0' && c <= '9') digit = (uint32_t)(c - '0');
		else if (c >= 'a' && c <= 'f') digit = (uint32_t)(c - 'a' + 10);
		else if (c >= 'A' && c <= 'F') digit = (uint32_t)(c - 'A' + 10);
		else return false;
		*value = *value * 16 + digit;
	}
	return true;
}

#endif
