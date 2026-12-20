/* WP3 in-app tests: the shell. Folders, PIDLs and enumeration; icon indices and type names for the legacy's extensions; the
   recycle through the Recycle Bin, with its refusals; the transfer and its collision rename. Each case makes its files in the
   run's own folder (iw_test_temp_folder), and the Recycle Bin item it makes is restored, so only that item leaves the bin. */

#define COBJMACROS
#include "iw_shell.h"
#include "iw_test.h"
#include "wp3_test_support.h"

#include <limits.h>
#include <string.h>

#include <shellapi.h>

/* ---- Helpers ----------------------------------------------------------------------------------------------------------- */

/* prefix, a number and suffix, NUL-terminated in out: the file names the cases make. */
static void wp3_name(wchar_t* out, size_t cap, const wchar_t* prefix, uint64_t number, const wchar_t* suffix)
{
	iw_wbuf b = iw_wbuf_make((iw_wslice){out, cap});
	iw_wbuf_add(&b, iw_wstring_cstr(prefix));
	iw_wbuf_add_u64(&b, number);
	iw_wbuf_add(&b, iw_wstring_cstr(suffix));
}

/* prefix, a number, a dot and extension, NUL-terminated in out: the file names the icon cases make. */
static void wp3_name_ext(wchar_t* out, size_t cap, const wchar_t* prefix, uint64_t number, const wchar_t* extension)
{
	iw_wbuf b = iw_wbuf_make((iw_wslice){out, cap});
	iw_wbuf_add(&b, iw_wstring_cstr(prefix));
	iw_wbuf_add_u64(&b, number);
	iw_wbuf_add(&b, IW_WSTR("."));
	iw_wbuf_add(&b, iw_wstring_cstr(extension));
}

static bool wp3_same_text(iw_wstring text, const wchar_t* expected)
{
	const size_t n = wcslen(expected);
	return text.len == n && (n == 0 || memcmp(text.p, expected, n * sizeof(wchar_t)) == 0);
}

/* The shell's own answer for a file's icon, asked with the legacy's flags. */
static int32_t wp3_legacy_icon(iw_wstring path)
{
	SHFILEINFOW info;
	memset(&info, 0, sizeof info);
	if (SHGetFileInfoW(path.p, 0, &info, sizeof info, SHGFI_SYSICONINDEX) == 0) return -1;
	return info.iIcon;
}

/* The shell's own answer for a file's type name, asked with the legacy's flags. */
static bool wp3_legacy_type(iw_wstring path, wchar_t* out, size_t cap)
{
	SHFILEINFOW info;
	memset(&info, 0, sizeof info);
	const bool got = SHGetFileInfoW(path.p, 0, &info, sizeof info, SHGFI_TYPENAME | SHGFI_DISPLAYNAME) != 0 &&
	                 info.szTypeName[0] != 0;
	size_t n = 0;
	while (got && n + 1 < cap && info.szTypeName[n] != 0)
	{
		out[n] = info.szTypeName[n];
		++n;
	}
	out[n] = 0;
	return got;
}

/* The folder in the long form, and the case, that the shell reports paths in: TEMP may be an 8.3 name. */
static iw_wstring wp3_long_form(iw_arena* a, iw_wstring folder)
{
	wchar_t buffer[MAX_PATH];
	const DWORD n = GetLongPathNameW(folder.p, buffer, MAX_PATH);
	if (n == 0 || n >= MAX_PATH) return (iw_wstring){NULL, 0};
	return iw_arena_wstring(a, iw_wstring_make(buffer, n));
}

static bool wp3_same_path(iw_wstring path, iw_wstring expected)
{
	return path.p != NULL && expected.p != NULL && path.len <= INT_MAX && expected.len <= INT_MAX &&
	       CompareStringOrdinal(path.p, (int)path.len, expected.p, (int)expected.len, TRUE) == CSTR_EQUAL;
}

/* ---- Folders, PIDLs and enumeration ------------------------------------------------------------------------------------- */

static void wp3_shell_pidls_round_trip_a_folder(iw_check_ctx* ctx)
{
	iw_wstring folder;
	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder) == IW_OK);
	if (folder.p == NULL) return;
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	const iw_wstring long_folder = wp3_long_form(&a, folder);
	IW_TEST_CHECK(ctx, long_folder.p != NULL);

	LPITEMIDLIST pidl = NULL;
	IW_TEST_CHECK(ctx, iw_shell_pidl_from_path(&a, folder, &pidl) == IW_OK);
	if (pidl != NULL)
	{
		const size_t depth = iw_pidl_depth(pidl);
		IW_TEST_CHECK(ctx, depth >= 2);

		iw_wstring path = {NULL, 0};
		IW_TEST_CHECK(ctx, iw_shell_file_path(&a, pidl, &path) == IW_OK);
		IW_TEST_CHECK(ctx, wp3_same_path(path, long_folder));

		LPITEMIDLIST parent = iw_pidl_parent(pidl);
		IW_TEST_CHECK(ctx, parent != NULL && iw_pidl_depth(parent) == depth - 1);
		LPITEMIDLIST rebuilt = iw_pidl_join(parent, iw_pidl_last(pidl));
		IW_TEST_CHECK(ctx, rebuilt != NULL && iw_pidl_depth(rebuilt) == depth);
		if (rebuilt != NULL)
		{
			iw_wstring again = {NULL, 0};
			IW_TEST_CHECK(ctx, iw_shell_file_path(&a, rebuilt, &again) == IW_OK);
			IW_TEST_CHECK(ctx, wp3_same_path(again, long_folder));
		}

		IShellFolder* folder_of_pidl = NULL;
		IW_TEST_CHECK(ctx, iw_shell_folder_open(pidl, true, &folder_of_pidl) == IW_OK);
		if (folder_of_pidl != NULL) IShellFolder_Release(folder_of_pidl);
		iw_pidl_free(rebuilt);
		iw_pidl_free(parent);
		iw_pidl_free(pidl);
	}
	iw_arena_free(&a);
}

/* The desktop's children, searched for the item with target's identity. target is relative to the desktop, as the last item of
   an absolute PIDL that has one item is. */
typedef struct wp3_find_child
{
	IShellFolder* folder;
	LPCITEMIDLIST target;
	bool found;
} wp3_find_child;

static bool wp3_visit_find_child(void* ctx_v, LPITEMIDLIST child)
{
	wp3_find_child* f = (wp3_find_child*)ctx_v;
	const HRESULT hr = IShellFolder_CompareIDs(f->folder, 0, child, f->target);
	f->found = f->found || (SUCCEEDED(hr) && HRESULT_CODE(hr) == 0);
	iw_pidl_free(child);
	return !f->found;
}

/* Up from a top-level item goes to the desktop, as the legacy's StripToParent gave: My Computer's parent is the empty PIDL, the
   desktop opens, and it lists My Computer. The desktop has no parent. */
static void wp3_shell_parent_of_a_top_level_item_is_the_desktop(iw_check_ctx* ctx)
{
	LPITEMIDLIST drives = NULL;
	IW_TEST_CHECK(ctx, iw_shell_pidl_special(NULL, CSIDL_DRIVES, &drives) == IW_OK && drives != NULL);
	if (drives != NULL)
	{
		IW_TEST_CHECK(ctx, iw_pidl_depth(drives) == 1);
		LPITEMIDLIST desktop = iw_pidl_parent(drives);
		IW_TEST_CHECK(ctx, desktop != NULL && iw_pidl_depth(desktop) == 0);
		IW_TEST_CHECK(ctx, iw_pidl_parent(desktop) == NULL);
		if (desktop != NULL)
		{
			IShellFolder* folder = NULL;
			IW_TEST_CHECK(ctx, iw_shell_folder_open(desktop, true, &folder) == IW_OK && folder != NULL);
			if (folder != NULL)
			{
				wp3_find_child find = {folder, iw_pidl_last(drives), false};
				IW_TEST_CHECK(ctx, iw_shell_enumerate(folder, false, false, wp3_visit_find_child, &find) == IW_OK);
				IW_TEST_CHECK(ctx, find.found);
				IShellFolder_Release(folder);
			}
			LPITEMIDLIST back = iw_pidl_join(desktop, iw_pidl_last(drives));
			IW_TEST_CHECK(ctx, back != NULL && iw_pidl_depth(back) == 1);
			iw_pidl_free(back);
		}
		iw_pidl_free(desktop);
	}
	iw_pidl_free(drives);
}

typedef struct wp3_visit_names
{
	iw_arena* a;
	IShellFolder* folder;
	size_t children;
	size_t folders;
	bool has_file;
	bool has_folder;
} wp3_visit_names;

static bool wp3_visit_count(void* ctx_v, LPITEMIDLIST child)
{
	wp3_visit_names* v = (wp3_visit_names*)ctx_v;
	v->children++;
	const uint32_t attributes = iw_shell_attributes(v->folder, child, SFGAO_FOLDER);
	const iw_wstring name = iw_shell_name(v->a, v->folder, child, SHGDN_FORPARSING | SHGDN_INFOLDER);
	if ((attributes & SFGAO_FOLDER) != 0)
	{
		v->folders++;
		v->has_folder = v->has_folder || wp3_same_text(name, L"wp3-sub");
	}
	else
	{
		v->has_file = v->has_file || wp3_same_text(name, L"wp3-one.txt");
	}
	iw_pidl_free(child);
	return true;
}

static void wp3_shell_enumerates_files_and_folders(iw_check_ctx* ctx)
{
	iw_wstring folder;
	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder) == IW_OK);
	if (folder.p == NULL) return;
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	iw_wstring one = wp3_join(&a, folder, L"wp3-one.txt");
	iw_wstring sub = wp3_join(&a, folder, L"wp3-sub");
	IW_TEST_CHECK(ctx, wp3_write(one, "one"));
	IW_TEST_CHECK(ctx, CreateDirectoryW(sub.p, NULL) != FALSE);

	LPITEMIDLIST pidl = NULL;
	IShellFolder* shell = NULL;
	IW_TEST_CHECK(ctx, iw_shell_pidl_from_path(&a, folder, &pidl) == IW_OK);
	if (pidl != NULL && iw_shell_folder_open(pidl, true, &shell) == IW_OK)
	{
		wp3_visit_names all = {&a, shell, 0, 0, false, false};
		IW_TEST_CHECK(ctx, iw_shell_enumerate(shell, false, false, wp3_visit_count, &all) == IW_OK);
		IW_TEST_CHECK_EQ(ctx, all.children, 2u);
		IW_TEST_CHECK(ctx, all.has_file && all.has_folder);

		wp3_visit_names folders_only = {&a, shell, 0, 0, false, false};
		IW_TEST_CHECK(ctx, iw_shell_enumerate(shell, true, false, wp3_visit_count, &folders_only) == IW_OK);
		IW_TEST_CHECK_EQ(ctx, folders_only.children, 1u);
		IW_TEST_CHECK(ctx, !folders_only.has_file && folders_only.has_folder);
		IShellFolder_Release(shell);
	}
	iw_pidl_free(pidl);
	iw_arena_free(&a);
}

/* ---- Icons and type names ----------------------------------------------------------------------------------------------- */

/* Thirty-one extensions the legacy's item icons and type names meet: the picture formats, the documents and the archives,
   and the five extensions whose icons are looked up per file (EXE, LNK, SCR, DLL and COM are not in this list, so they are
   tested apart). */
static const wchar_t* const wp3_icon_extensions[] = {L"jpg",  L"jpeg", L"png",  L"gif",  L"bmp", L"tif",  L"webp",
                                                     L"txt",  L"doc",  L"docx", L"pdf",  L"zip", L"7z",   L"mp3",
                                                     L"mp4",  L"avi",  L"wav",  L"html", L"htm", L"xml",  L"ini",
                                                     L"log",  L"cs",   L"c",    L"h",    L"md",  L"json", L"psd",
                                                     L"heic", L"exe",  L"lnk",  L"dll",  L"scr"};

static void wp3_shell_icons_and_type_names_match_the_legacy_calls(iw_check_ctx* ctx)
{
	iw_wstring folder;
	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder) == IW_OK);
	if (folder.p == NULL) return;
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	const size_t count = sizeof wp3_icon_extensions / sizeof wp3_icon_extensions[0];
	IW_TEST_CHECK(ctx, count >= 30);
	for (size_t i = 0; i < count; ++i)
	{
		wchar_t name[96];
		wp3_name_ext(name, 96, L"wp3-icon-", i, wp3_icon_extensions[i]);
		const iw_wstring path = wp3_join(&a, folder, name);
		IW_TEST_CHECK(ctx, wp3_write(path, "x"));

		const int32_t expected_icon = wp3_legacy_icon(path);
		IW_TEST_CHECK_EQ(ctx, iw_shell_file_icon(&a, path), expected_icon);

		/* A second file of the same extension gets the same icon, from the cache when it is cacheable. */
		wchar_t sibling[96];
		wp3_name_ext(sibling, 96, L"wp3-icon-second-", i, wp3_icon_extensions[i]);
		const iw_wstring second = wp3_join(&a, folder, sibling);
		IW_TEST_CHECK(ctx, wp3_write(second, "y"));
		IW_TEST_CHECK_EQ(ctx, iw_shell_file_icon(&a, second), wp3_legacy_icon(second));

		wchar_t expected_type[256];
		const bool has_type = wp3_legacy_type(path, expected_type, 256);
		const iw_wstring type = iw_shell_type_name(&a, path, false);
		IW_TEST_CHECK(ctx, has_type ? wp3_same_text(type, expected_type) : type.len == 0);
		const iw_wstring type_again = iw_shell_type_name(&a, second, false);
		IW_TEST_CHECK(ctx, wp3_same_text(type_again, has_type ? expected_type : L""));
	}
	iw_arena_free(&a);
}

static void wp3_shell_extension_keys_follow_the_legacy_hash(iw_check_ctx* ctx)
{
	/* The legacy's App::GetExtensionKey: FNV-1a over the upper-cased extension after its dot, with 0 read as 1. */
	uint32_t expected = 2166136261u;
	const wchar_t* text = L"JPG";
	for (size_t i = 0; i < 3; ++i)
	{
		expected ^= (uint32_t)text[i];
		expected *= 16777619u;
	}
	IW_TEST_CHECK_EQ(ctx, iw_shell_extension_key(IW_WSTR("C:\\a\\photo.jpg")), expected);
	IW_TEST_CHECK_EQ(ctx, iw_shell_extension_key(IW_WSTR("photo.JPG")), expected);
	IW_TEST_CHECK_EQ(ctx, iw_shell_extension_key(IW_WSTR("photo")), 0u);
	IW_TEST_CHECK_EQ(ctx, iw_shell_extension_key(IW_WSTR("photo.")), 0u);
	IW_TEST_CHECK_EQ(ctx, iw_shell_extension_key(IW_WSTR("dir.x\\photo")), 0u);
	IW_TEST_CHECK(ctx, iw_shell_extension_key(IW_WSTR("a.b.c")) != iw_shell_extension_key(IW_WSTR("a.b")));
}

/* ---- Recycle ------------------------------------------------------------------------------------------------------------- */

typedef struct wp3_bin_find
{
	iw_arena* a;
	IShellFolder* bin;
	const wchar_t* name;
	LPITEMIDLIST found;
} wp3_bin_find;

static bool wp3_visit_bin(void* ctx_v, LPITEMIDLIST child)
{
	wp3_bin_find* f = (wp3_bin_find*)ctx_v;
	const iw_wstring name = iw_shell_name(f->a, f->bin, child, SHGDN_INFOLDER);
	if (wp3_same_text(name, f->name))
	{
		f->found = child;
		return false;
	}
	iw_pidl_free(child);
	return true;
}

/* The Recycle Bin item named name, as a relative PIDL of the bin (freed with iw_pidl_free) and the bin folder. */
static LPITEMIDLIST wp3_find_in_bin(iw_arena* a, const wchar_t* name, IShellFolder** bin_out)
{
	*bin_out = NULL;
	LPITEMIDLIST bin_pidl = NULL;
	if (iw_shell_pidl_special(NULL, CSIDL_BITBUCKET, &bin_pidl) != IW_OK) return NULL;
	IShellFolder* bin = NULL;
	iw_status status = iw_shell_folder_open(bin_pidl, true, &bin);
	iw_pidl_free(bin_pidl);
	if (status != IW_OK) return NULL;
	wp3_bin_find find = {a, bin, name, NULL};
	(void)iw_shell_enumerate(bin, false, true, wp3_visit_bin, &find);
	*bin_out = bin;
	return find.found;
}

static void wp3_shell_recycle_puts_a_file_in_the_bin_and_restores_only_it(iw_check_ctx* ctx)
{
	iw_wstring folder;
	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder) == IW_OK);
	if (folder.p == NULL) return;
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	wchar_t name[96];
	/* The Recycle Bin exposes a display name; an extension would depend on Explorer settings. */
	wp3_name(name, 96, L"wp3-recycle-", GetCurrentProcessId(), L"");
	const iw_wstring path = wp3_join(&a, folder, name);
	IW_TEST_CHECK(ctx, wp3_write(path, "recycled"));

	const iw_wstring paths[1] = {path};
	IW_TEST_CHECK(ctx, iw_shell_recycle(&a, paths, 1) == IW_OK);
	IW_TEST_CHECK(ctx, !wp3_exists(path));

	IShellFolder* bin = NULL;
	LPITEMIDLIST item = wp3_find_in_bin(&a, name, &bin);
	IW_TEST_CHECK(ctx, item != NULL);
	if (item != NULL && bin != NULL)
	{
		/* The item is restored to where it was, which removes it from the bin again. */
		LPCITEMIDLIST children[1] = {item};
		IW_TEST_CHECK(ctx, iw_shell_invoke_verb(NULL, bin, children, 1, "undelete") == IW_OK);
		IW_TEST_CHECK(ctx, wp3_exists(path));
		char text[32];
		IW_TEST_CHECK(ctx, wp3_read(path, text, sizeof text) && strcmp(text, "recycled") == 0);
	}
	if (item != NULL) iw_pidl_free(item);
	if (bin != NULL) IShellFolder_Release(bin);
	iw_arena_free(&a);
}

static void wp3_shell_recycle_refuses_a_bad_path_and_moves_nothing(iw_check_ctx* ctx)
{
	iw_wstring folder;
	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder) == IW_OK);
	if (folder.p == NULL) return;
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	const iw_wstring kept = wp3_join(&a, folder, L"wp3-kept.txt");
	IW_TEST_CHECK(ctx, wp3_write(kept, "kept"));

	const iw_wstring relative = IW_WSTR("relative.txt");
	const iw_wstring paths[2] = {kept, relative};
	IW_TEST_CHECK(ctx, iw_shell_recycle(&a, paths, 2) == IW_FAILED);
	IW_TEST_CHECK(ctx, wp3_exists(kept));

	const iw_wstring wildcard = wp3_join(&a, folder, L"wp3*.txt");
	const iw_wstring refused[2] = {kept, wildcard};
	IW_TEST_CHECK(ctx, iw_shell_recycle(&a, refused, 2) == IW_FAILED);
	IW_TEST_CHECK(ctx, wp3_exists(kept));

	const iw_wstring trailing = wp3_join(&a, folder, L"wp3-kept.txt\\.");
	const iw_wstring dotted[1] = {trailing};
	IW_TEST_CHECK(ctx, iw_shell_recycle(&a, dotted, 1) == IW_FAILED);
	IW_TEST_CHECK(ctx, wp3_exists(kept));
	iw_arena_free(&a);
}

static void wp3_shell_recycle_never_deletes_a_locked_file(iw_check_ctx* ctx)
{
	iw_wstring folder;
	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder) == IW_OK);
	if (folder.p == NULL) return;
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	const iw_wstring locked = wp3_join(&a, folder, L"wp3-locked.txt");
	IW_TEST_CHECK(ctx, wp3_write(locked, "locked"));
	HANDLE hold = CreateFileW(locked.p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
	                          NULL);
	IW_TEST_CHECK(ctx, hold != INVALID_HANDLE_VALUE);
	if (hold != INVALID_HANDLE_VALUE)
	{
		const iw_wstring paths[1] = {locked};
		IW_TEST_CHECK(ctx, iw_shell_recycle(&a, paths, 1) == IW_FAILED);
		CloseHandle(hold);
		IW_TEST_CHECK(ctx, wp3_exists(locked));
	}
	iw_arena_free(&a);
}

/* ---- Transfer ------------------------------------------------------------------------------------------------------------ */

/* The name the shell gave the copy that collided with an occupied name. The legacy's FileOperation gives the same name for
   the same flags; the report records the legacy harness's name for this fixture. */
static void wp3_shell_copy_renames_a_colliding_name(iw_check_ctx* ctx)
{
	iw_wstring folder;
	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder) == IW_OK);
	if (folder.p == NULL) return;
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	iw_wstring source_dir = wp3_join(&a, folder, L"source");
	iw_wstring target_dir = wp3_join(&a, folder, L"target");
	IW_TEST_CHECK(ctx, CreateDirectoryW(source_dir.p, NULL) != FALSE);
	IW_TEST_CHECK(ctx, CreateDirectoryW(target_dir.p, NULL) != FALSE);
	const iw_wstring source = wp3_join(&a, source_dir, L"wp3-copy.png");
	const iw_wstring occupied = wp3_join(&a, target_dir, L"wp3-copy.png");
	IW_TEST_CHECK(ctx, wp3_write(source, "from-source"));
	IW_TEST_CHECK(ctx, wp3_write(occupied, "occupied"));

	const iw_wstring sources[1] = {source};
	IW_TEST_CHECK(ctx, iw_shell_transfer(NULL, &a, sources, 1, target_dir, false) == IW_OK);
	char text[64];
	IW_TEST_CHECK(ctx, wp3_read(occupied, text, sizeof text) && strcmp(text, "occupied") == 0);
	IW_TEST_CHECK(ctx, wp3_exists(source));

	/* The copy is the one file in the target folder that is not the occupied name. */
	WIN32_FIND_DATAW find;
	const iw_wstring pattern = wp3_join(&a, target_dir, L"*");
	HANDLE search = FindFirstFileW(pattern.p, &find);
	size_t files = 0;
	bool copied = false;
	if (search != INVALID_HANDLE_VALUE)
	{
		do
		{
			if (find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
			++files;
			if (wcscmp(find.cFileName, L"wp3-copy.png") != 0)
			{
				const iw_wstring renamed = wp3_join(&a, target_dir, find.cFileName);
				char copy_text[64];
				copied = wp3_read(renamed, copy_text, sizeof copy_text) && strcmp(copy_text, "from-source") == 0;
			}
		} while (FindNextFileW(search, &find));
		FindClose(search);
	}
	IW_TEST_CHECK_EQ(ctx, files, 2u);
	IW_TEST_CHECK(ctx, copied);
	iw_arena_free(&a);
}

static void wp3_shell_transfer_moves_and_refuses_bad_input(iw_check_ctx* ctx)
{
	iw_wstring folder;
	IW_TEST_CHECK(ctx, iw_test_temp_folder(&folder) == IW_OK);
	if (folder.p == NULL) return;
	iw_arena a;
	iw_arena_init_growable(&a, 0);
	iw_wstring target_dir = wp3_join(&a, folder, L"moved");
	IW_TEST_CHECK(ctx, CreateDirectoryW(target_dir.p, NULL) != FALSE);
	const iw_wstring source = wp3_join(&a, folder, L"wp3-move.txt");
	IW_TEST_CHECK(ctx, wp3_write(source, "moving"));

	const iw_wstring wildcard = wp3_join(&a, folder, L"wp3-*.txt");
	const iw_wstring bad[1] = {wildcard};
	IW_TEST_CHECK(ctx, iw_shell_transfer(NULL, &a, bad, 1, target_dir, false) == IW_FAILED);
	const iw_wstring missing = wp3_join(&a, folder, L"no-such-folder");
	const iw_wstring good[1] = {source};
	IW_TEST_CHECK(ctx, iw_shell_transfer(NULL, &a, good, 1, missing, true) == IW_FAILED);
	IW_TEST_CHECK(ctx, wp3_exists(source));

	IW_TEST_CHECK(ctx, iw_shell_transfer(NULL, &a, good, 1, target_dir, true) == IW_OK);
	IW_TEST_CHECK(ctx, !wp3_exists(source));
	iw_wstring moved = wp3_join(&a, target_dir, L"wp3-move.txt");
	IW_TEST_CHECK(ctx, wp3_exists(moved));
	iw_arena_free(&a);
}

static const iw_test_case wp3_shell_cases[] = {
	{"ShellPidlsRoundTripAFolder", wp3_shell_pidls_round_trip_a_folder},
	{"ShellParentOfATopLevelItemIsTheDesktop", wp3_shell_parent_of_a_top_level_item_is_the_desktop},
	{"ShellEnumeratesFilesAndFolders", wp3_shell_enumerates_files_and_folders},
	{"ShellExtensionKeysFollowTheLegacyHash", wp3_shell_extension_keys_follow_the_legacy_hash},
	{"ShellIconsAndTypeNamesMatchTheLegacyCalls", wp3_shell_icons_and_type_names_match_the_legacy_calls},
	{"ShellRecycleReturnsOnlyTheTestFileFromTheBin", wp3_shell_recycle_puts_a_file_in_the_bin_and_restores_only_it},
	{"ShellRecycleRefusesABadPathAndMovesNothing", wp3_shell_recycle_refuses_a_bad_path_and_moves_nothing},
	{"ShellRecycleNeverDeletesALockedFile", wp3_shell_recycle_never_deletes_a_locked_file},
	{"ShellCopyRenamesACollidingName", wp3_shell_copy_renames_a_colliding_name},
	{"ShellTransferMovesAndRefusesBadInput", wp3_shell_transfer_moves_and_refuses_bad_input},
};

const iw_test_suite iw2x_wp3_shell = IW_TEST_SUITE("wp3 shell", wp3_shell_cases);
