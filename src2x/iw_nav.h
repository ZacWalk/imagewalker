/* ImageWalker 2.0, 2.2 and 2.3 in C: favourites and history, the places the copy, move and go-to menus and the back and forward
   buttons take the user to.

   The legacy FavouriteState and HistoryState (ViewModelState.h) are ported with their rules. Favourites are the settings'
   Settings\CopyToList: the list is edited where the settings hold it, so it is saved with the rest of the settings and there
   is no second copy. History is not saved; its entries are path strings in the navigation state's arena. The implementation is
   iw_nav.c. */

#ifndef IW_NAV_H
#define IW_NAV_H

#include "iw_base.h"
#include "iw_settings.h"
#include "iw_sys.h"
#include "iw_text.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* The favourites hold at most this many entries before a new one is added: the oldest goes first, so nine are kept (MaxSize). */
#define IW_FAVOURITE_MAX 8

/* The history keeps at most this many entries (ViewModelState.h: 10). */
#define IW_HISTORY_MAX 10

typedef struct iw_nav_state
{
	iw_arena arena;                     /* the history's strings: copied in, kept until the program ends */
	iw_wstring history[IW_HISTORY_MAX]; /* oldest first */
	size_t history_count;
	int32_t history_pos; /* the entry shown, or -1 when there is none */
} iw_nav_state;

/* Adds a favourite (FavouriteState::Add): an equal entry is removed first, then the oldest is dropped when more than
   IW_FAVOURITE_MAX remain, and the new one is appended. Compared without case, as shell paths are. The strings are copied into the
   settings' arena. */
iw_status iw_nav_favourite_add(iw_settings* settings, iw_wstring path);
/* Moves the favourite at index to the end and returns its path (FavouriteState::UseItem). False for an index out of range. */
bool iw_nav_favourite_use(iw_settings* settings, size_t index, iw_wstring* path);
/* Keeps only the favourites that still open, as FavouriteState::Load does, and makes the defaults (My Pictures, Desktop, Drives and
   Personal, in that order) when none is left. */
void iw_nav_favourites_load(iw_settings* settings);
/* Makes the defaults, each added in that order (FavouriteState::DefaultFavorites). Entries that do not open are skipped. */
void iw_nav_favourite_defaults(iw_settings* settings);
void iw_nav_favourite_clear(iw_settings* settings);

/* Adds an entry to the history (HistoryState::HistoryAdd): an entry equal to the current one does nothing; entries after the current one
   are dropped; the list keeps the last IW_HISTORY_MAX. The current entry becomes the new one. */
iw_status iw_nav_history_add(iw_nav_state* nav, iw_wstring path);
/* Moves the current entry by delta, to an older or a newer one, and returns it (HistoryState::SetHistoryPos). Out of range beeps and
   returns false, and nothing changes. */
bool iw_nav_history_move(iw_nav_state* nav, int32_t delta, iw_wstring* path);
bool iw_nav_can_back(const iw_nav_state* nav);
bool iw_nav_can_forward(const iw_nav_state* nav);

#ifdef __cplusplus
}
#endif

#endif
