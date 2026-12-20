/* ImageWalker 2.0, 2.2 and 2.3 in C: favourites and history (iw_nav.h).

   The ports are of ViewModelState.h's FavouriteState (Add, UseItem, Load, DefaultFavorites) and HistoryState (HistoryAdd,
   SetHistoryPos, CanBrowseBack and CanBrowseForward). A favourite is its parsing name, as Settings\CopyToList keeps it. Two
   entries are the same when their text is equal without case, which is how the shell compares file system paths. */

#define COBJMACROS

#include "iw_nav.h"

#include "iw_shell.h"

/* Replaces the favourites with a new array of count entries, in the settings' arena. */
static bool favourites_replace(iw_settings* settings, const iw_wstring* entries, size_t count)
{
	iw_wstring* list = NULL;
	if (count != 0)
	{
		list = (iw_wstring*)iw_arena_array(&settings->strings, count, sizeof(iw_wstring), sizeof(void*));
		if (list == NULL) return false;
		for (size_t i = 0; i < count; ++i) list[i] = entries[i];
	}
	settings->favourites.p = list;
	settings->favourites.count = count;
	return true;
}

iw_status iw_nav_favourite_add(iw_settings* settings, iw_wstring path)
{
	const size_t total = settings->favourites.count;
	const iw_wstring* old = settings->favourites.p;
	bool removed = false;
	size_t kept_count = 0;

	iw_wstring* kept = (iw_wstring*)iw_arena_array(&settings->strings, total + 1, sizeof(iw_wstring), sizeof(void*));
	if (kept == NULL) return IW_RESOURCE_LIMIT;

	/* The first equal entry is removed (FavouriteState::Add). */
	for (size_t i = 0; i < total; ++i)
	{
		if (!removed && iw_wstring_eq_ci(old[i], path))
		{
			removed = true;
			continue;
		}
		kept[kept_count++] = old[i];
	}

	/* When more than IW_FAVOURITE_MAX remain, the oldest goes; the new one is then appended, so IW_FAVOURITE_MAX + 1 are kept. */
	size_t first = 0;
	if (kept_count > IW_FAVOURITE_MAX) first = 1;

	const iw_wstring copy = iw_arena_wstring(&settings->strings, path);
	if (copy.p == NULL) return IW_RESOURCE_LIMIT;
	kept[kept_count++] = copy;

	if (!favourites_replace(settings, kept + first, kept_count - first)) return IW_RESOURCE_LIMIT;
	return IW_OK;
}

bool iw_nav_favourite_use(iw_settings* settings, size_t index, iw_wstring* path)
{
	const size_t total = settings->favourites.count;
	if (index >= total) return false;

	/* UseItem: the entry moves to the end, as the most recent, and it is the one returned. */
	const iw_wstring* old = settings->favourites.p;
	const iw_wstring chosen = old[index];
	iw_wstring* moved = (iw_wstring*)iw_arena_array(&settings->strings, total, sizeof(iw_wstring), sizeof(void*));
	if (moved == NULL) return false;
	size_t n = 0;
	for (size_t i = 0; i < total; ++i)
	{
		if (i != index) moved[n++] = old[i];
	}
	moved[n++] = chosen;
	if (!favourites_replace(settings, moved, n)) return false;
	*path = chosen;
	return true;
}

void iw_nav_favourite_clear(iw_settings* settings)
{
	settings->favourites.p = NULL;
	settings->favourites.count = 0;
}

/* The parsing name of a shell item given by its absolute PIDL, copied into the settings' arena. */
static iw_wstring favourite_name_of(iw_settings* settings, LPITEMIDLIST absolute)
{
	iw_wstring name = {NULL, 0};
	IShellFolder* desktop = NULL;
	if (iw_shell_desktop(&desktop) != IW_OK) return name;
	name = iw_shell_name(&settings->strings, desktop, absolute, SHGDN_FORPARSING);
	IShellFolder_Release(desktop);
	return name;
}

void iw_nav_favourite_defaults(iw_settings* settings)
{
	/* The order of FavouriteState::DefaultFavorites: My Pictures, Desktop, Drives, Personal. A location that does not open is skipped. */
	static const int csidl[] = {CSIDL_MYPICTURES, CSIDL_DESKTOP, CSIDL_DRIVES, CSIDL_PERSONAL};

	for (size_t i = 0; i < sizeof csidl / sizeof csidl[0]; ++i)
	{
		LPITEMIDLIST pidl = NULL;
		if (iw_shell_pidl_special(NULL, csidl[i], &pidl) != IW_OK) continue;
		const iw_wstring name = favourite_name_of(settings, pidl);
		iw_pidl_free(pidl);
		if (name.p != NULL) (void)iw_nav_favourite_add(settings, name);
	}
}

void iw_nav_favourites_load(iw_settings* settings)
{
	iw_arena scratch;
	iw_arena_init_growable(&scratch, 0);

	/* The favourites that still open are kept, in their order: the others are dropped (FavouriteState::Load). */
	const size_t total = settings->favourites.count;
	const iw_wstring* old = settings->favourites.p;
	iw_wstring* kept = total != 0
	                       ? (iw_wstring*)iw_arena_array(&settings->strings, total, sizeof(iw_wstring), sizeof(void*))
	                       : NULL;
	size_t n = 0;
	for (size_t i = 0; i < total && kept != NULL; ++i)
	{
		const iw_arena_mark mark = iw_arena_save(&scratch);
		LPITEMIDLIST pidl = NULL;
		if (iw_shell_pidl_from_path(&scratch, old[i], &pidl) == IW_OK)
		{
			iw_pidl_free(pidl);
			kept[n++] = old[i];
		}
		iw_arena_restore(&scratch, mark);
	}
	(void)favourites_replace(settings, kept, n);
	iw_arena_free(&scratch);

	if (settings->favourites.count == 0) iw_nav_favourite_defaults(settings);
}

iw_status iw_nav_history_add(iw_nav_state* nav, iw_wstring path)
{
	if (nav->history_pos != -1 && nav->history_count != 0)
	{
		/* Adding the entry that is shown changes nothing; the entries after it are dropped (HistoryAdd). */
		if (iw_wstring_eq_ci(nav->history[nav->history_pos], path)) return IW_OK;
		nav->history_count = (size_t)nav->history_pos + 1;
	}

	if (nav->history_count == IW_HISTORY_MAX)
	{
		for (size_t i = 1; i < nav->history_count; ++i) nav->history[i - 1] = nav->history[i];
		--nav->history_count;
	}

	const iw_wstring copy = iw_arena_wstring(&nav->arena, path);
	if (copy.p == NULL) return IW_RESOURCE_LIMIT;
	nav->history[nav->history_count++] = copy;
	nav->history_pos = (int32_t)nav->history_count - 1;
	return IW_OK;
}

bool iw_nav_history_move(iw_nav_state* nav, int32_t delta, iw_wstring* path)
{
	const int64_t target = (int64_t)nav->history_pos + delta;
	if (target < 0 || target >= (int64_t)nav->history_count)
	{
		MessageBeep(MB_OK);
		return false;
	}
	nav->history_pos = (int32_t)target;
	*path = nav->history[nav->history_pos];
	return true;
}

bool iw_nav_can_back(const iw_nav_state* nav)
{
	return nav->history_pos > 0;
}

bool iw_nav_can_forward(const iw_nav_state* nav)
{
	return nav->history_pos < (int32_t)nav->history_count - 1;
}
