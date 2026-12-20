/* ImageWalker 2.0, 2.2 and 2.3 in C: the application's state, its start and its exit.

   dd's rule is that an application's state is one struct, defined once and static, never allocated. app below is that
   struct. It holds what every package shares: the release, the settings, the log, the crash reporter, the workers, the
   open folder, the shown document, the navigation lists and the main window's handles. A window class keeps its own
   state in a static struct inside its module, and the other windows reach it through the handles in app.ui. Nothing in
   app is allocated by itself: the arenas inside it are initialised at start-up and freed at exit, in the order
   iw_app_free gives.

   Memory plan (docs/design.md, "Data": pools for thumbnails, no per-message allocation):
    app.startup               paths and other start-up strings: from start-up to exit
    app.settings.strings      the settings' strings, replaced whole on each load
    app.folder.arena          the open listing: items, names, paths. Freed when another folder opens, once no worker
                              holds an item
    app.folder.thumbs[]       the folder's thumbnails: two pools of fixed-size slots, one per pixel depth, freed whole
                              with the folder or when the thumbnail size changes; an item holds a pool and a slot index
                              (iw_folder.h), never a pointer
    app.folder.search_arena   the matches of the current search, appended under app.folder.lock (iw_folder.h)
    app.doc.arena, app.doc.image   the shown document: undo blobs, path and text; the image has its own arena
    app.nav.arena             favourites and history strings
    scratch                   per call, a growable arena the caller makes and frees (decodes, saves, prints)
    icon and type caches      process lifetime, freed at exit
    pens, brushes, fonts      process lifetime, as the legacy kept them

   Publication: a worker reaches the UI thread only through iw_post_to_ui (iw_work.h), and a message carries words,
   never memory it allocated for the message. The two rules, which every package follows:
    1. Results that are text or records are appended to the owner's arena under the owner's lock, and the message says
       how far the UI may read: LPARAM is the count after the append (iw_publish_count), WPARAM the generation the
       request was made under (iw_publish_generation). The UI reads the new records under the same lock and drops the
       message when the generation has moved on.
    2. A result that is one block (a load's decoded document) is handed over whole: LPARAM is its address, WPARAM the
       generation. The receiver owns the block from then on. When the post fails the poster still owns it and frees it.
   Messages that carry no payload pass zero, and the UI reads the state it needs under the lock. */

#ifndef IW_APP_H
#define IW_APP_H

#include "iw_base.h"
#include "iw_doc.h"
#include "iw_dpi.h"
#include "iw_folder.h"
#include "iw_release.h"
#include "iw_settings.h"
#include "iw_sys.h"
#include "iw_text.h"
#include "iw_ui.h"
#include "iw_work.h"

#include <stdbool.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

typedef struct iw_app
{
	const iw_release* rel;    /* the release's data, from its data file at start-up */
	iw_wstring module_dir;    /* the executable's folder, without a trailing backslash */
	iw_wstring exe_stem;      /* the executable's file name without .exe: its settings and log names */
	iw_wstring settings_path; /* <module_dir>\<exe_stem>.ini */
	iw_wstring log_path;      /* <module_dir>\<exe_stem>.log */
	iw_arena startup;         /* start-up to exit: the paths above and the other start-up strings */
	bool testing;             /* /test: no log and no crash reporter; the settings are still loaded and saved */
	bool exiting;             /* set before the workers stop, so a late post is dropped */
	int32_t text_extent;      /* the height of "X" in the thumbnail text style (the legacy's App.m_nTextExtent) */

	iw_settings settings;
	iw_log_state log;
	iw_crash_state crash;
	iw_workers workers;
	iw_folder_state folder;
	iw_doc_state doc;
	iw_nav_state nav;
	iw_icon_cache icons; /* extension key to system icon index */
	iw_ui_state ui;
} iw_app;

/* The one state. Defined in iw_app.c. */
extern iw_app app;

static inline int32_t iw_ui_px(int32_t value)
{
	return iw_dpi_scale(value, app.ui.dpi);
}

static inline int32_t iw_ui_metric(int32_t metric)
{
	return iw_dpi_metric(metric, app.ui.dpi);
}

/* Start-up in the order of the legacy main.cpp: the crash reporter and the log (not for /test), COM, OLE and the common
   controls (not for /test), then App.Init's work: the release, the settings, the start-up log line, the palette and the
   text measure. Returns false when a start-up box has been shown and the process must end without its exit line. */
bool iw_app_start(iw_app* state, iw_args args, HINSTANCE instance);
/* Exit in the legacy order: the workers stop, the settings are saved, the caches are freed, COM is released, and
   the log takes the exit code and closes (not for /test). Returns exit_code. The window is destroyed before this
   call. */
int iw_app_free(iw_app* state, int exit_code);

/* The two words a publication carries (see the rules above). A message's WPARAM and LPARAM are these values as
   they are: nothing is allocated for them. */
static inline WPARAM iw_publish_generation(uint32_t generation)
{
	return (WPARAM)generation;
}

static inline uint32_t iw_publish_generation_of(WPARAM word)
{
	return (uint32_t)word;
}

static inline LPARAM iw_publish_count(uint32_t count)
{
	return (LPARAM)count;
}

static inline uint32_t iw_publish_count_of(LPARAM word)
{
	return (uint32_t)word;
}

/* The start-up failure the legacy showed when the main window could not be created (IW::startup_exception): the start
   text, the reinstall advice, and the Help button. */
void iw_app_show_start_failure(void);

#ifdef __cplusplus
}
#endif

#endif
