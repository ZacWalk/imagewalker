/* WP6 fixture: the folder the listing and search checks open. It is made from the golden's times table (tests\golden\iw2x\folder\
   fixture_times.txt), so the goldens do not depend on when the files were checked out. The legacy harness that wrote the
   goldens, which is not in the repository, made the same folder. */

#ifndef WP6_FIXTURE_H
#define WP6_FIXTURE_H

#include "iw_app.h"
#include "iw_file.h"
#include "iw_folder.h"
#include "iw_text.h"
#include "wp6_golden_text.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <windows.h>

#define WP6_NAME_CHARS 260

/* The next space-separated word of line, from *at. An empty word when the line has no more. */
static inline wp6_text wp6_word(wp6_text line, size_t* at)
{
	wp6_text word;
	while (*at < line.len && line.p[*at] == ' ') ++*at;
	word.p = line.p + *at;
	word.len = 0;
	while (*at < line.len && line.p[*at] != ' ')
	{
		++*at;
		++word.len;
	}
	return word;
}

/* Makes the fixture in folder from the times table: each entry is made as its name says, copied from fixture_dir or created
   as an empty folder, and given its creation and last-write times. */
static inline bool wp6_make_fixture(iw_wstring folder, iw_wstring fixture_dir, const char* times, size_t times_length)
{
	iw_arena arena;
	size_t cursor = 0;
	wp6_text line;
	bool ok = true;

	iw_arena_init_growable(&arena, 4096);
	while (ok && wp6_next_line(times, times_length, &cursor, &line))
	{
		size_t at = 0;
		wp6_text name;
		wp6_text creation_text;
		wp6_text write_text;
		wchar_t name_text[WP6_NAME_CHARS];
		uint64_t creation = 0;
		uint64_t write = 0;
		bool folder_entry;
		size_t i;
		iw_wstring target;
		iw_wstring source;
		FILETIME created_at;
		FILETIME written_at;
		HANDLE handle;

		if (line.len == 0 || line.p[0] == '#') continue;
		name = wp6_word(line, &at);
		creation_text = wp6_word(line, &at);
		write_text = wp6_word(line, &at);
		folder_entry = name.len > 0 && name.p[name.len - 1] == '/';
		if (folder_entry) --name.len;
		ok = name.len > 0 && name.len < WP6_NAME_CHARS && wp6_u64(creation_text, &creation) &&
		     wp6_u64(write_text, &write);
		if (!ok) break;
		for (i = 0; i < name.len; ++i) name_text[i] = (wchar_t)(unsigned char)name.p[i];
		target = iw_path_join(&arena, folder, iw_wstring_make(name_text, name.len));
		source = iw_path_join(&arena, fixture_dir, iw_wstring_make(name_text, name.len));
		ok = target.p != NULL && source.p != NULL &&
		     (folder_entry ? CreateDirectoryW(target.p, NULL) != FALSE : CopyFileW(source.p, target.p, FALSE) != FALSE);
		if (!ok) break;

		created_at.dwLowDateTime = (DWORD)creation;
		created_at.dwHighDateTime = (DWORD)(creation >> 32);
		written_at.dwLowDateTime = (DWORD)write;
		written_at.dwHighDateTime = (DWORD)(write >> 32);
		handle = CreateFileW(target.p, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
		                     FILE_FLAG_BACKUP_SEMANTICS, NULL);
		ok = handle != INVALID_HANDLE_VALUE && SetFileTime(handle, &created_at, NULL, &written_at) != FALSE;
		if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
	}
	iw_arena_free(&arena);
	return ok;
}

/* Waits, for at most timeout_ms, until every item of the open folder has had its thumbnail pass. */
static inline bool wp6_wait_until_loaded(DWORD timeout_ms)
{
	const DWORD start = GetTickCount();
	while (iw_folder_percent_loaded(&app.folder) < 100)
	{
		if (GetTickCount() - start > timeout_ms) return false;
		Sleep(10);
	}
	return true;
}

#endif
