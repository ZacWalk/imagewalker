/* ImageWalker 2.0, 2.2 and 2.3 in C: renaming (iw_rename.h).

   The ports are of RenameCopies.h (FormatRenameName, IsRenameCopyName, RenameCopyUnchanged, BuildRenamePlan, CopyRenamePlan),
   ViewRenameDlg.h (CRenameDlg's split and join, and the SetFileName of the single rename) and CRenameSelected::Rename's split of
   each path into a folder, a stem and an extension, which std::filesystem makes. The comparisons of names are without case, as
   CString::CompareNoCase makes them. */

#define COBJMACROS

#include "iw_rename.h"

#include "iw_shell.h"

#include <wctype.h>

/* ---- Names --------------------------------------------------------------------------------------------------------------- */

/* Whether two names are equal without case (CString::CompareNoCase), for the ASCII and the Latin range the shell's names use here. */
static bool rename_eq_ci(iw_wstring a, iw_wstring b)
{
	return iw_wstring_eq_ci(a, b);
}

/* A copy of text in the arena, or a null string when the arena refuses it. */
static iw_wstring rename_copy(iw_arena* a, iw_wstring text)
{
	return iw_arena_wstring(a, text);
}

/* The parent folder of a path, as std::filesystem's parent_path gives it: the text before the last separator. A drive root keeps
   its backslash ("C:\" for "C:\x.jpg"). */
static iw_wstring rename_parent(iw_wstring path)
{
	size_t sep = path.len;
	while (sep > 0 && path.p[sep - 1] != L'\\' && path.p[sep - 1] != L'/') --sep;
	if (sep == 0) return iw_wstring_make(path.p, 0);
	size_t end = sep - 1;
	if (end == 2 && path.p[1] == L':') return iw_wstring_make(path.p, 3); /* "C:" and its backslash */
	return iw_wstring_make(path.p, end);
}

/* The file name: the text after the last separator. */
static iw_wstring rename_leaf(iw_wstring path)
{
	size_t sep = path.len;
	while (sep > 0 && path.p[sep - 1] != L'\\' && path.p[sep - 1] != L'/') --sep;
	return iw_wstring_make(path.p + sep, path.len - sep);
}

/* std::filesystem's stem and extension of a file name: the extension is from the last dot, unless the dot is the first character
   or the name is "." or "..". */
static void rename_stem_and_extension(iw_wstring name, iw_wstring* stem, iw_wstring* ext)
{
	*stem = name;
	*ext = iw_wstring_make(name.p + name.len, 0);
	if (iw_wstring_eq(name, IW_WSTR(".")) || iw_wstring_eq(name, IW_WSTR(".."))) return;

	size_t dot = name.len;
	while (dot > 0 && name.p[dot - 1] != L'.') --dot;
	if (dot == 0 || dot == 1) return; /* no dot, or a leading one */
	*stem = iw_wstring_make(name.p, dot - 1);
	*ext = iw_wstring_make(name.p + dot - 1, name.len - (dot - 1));
}

iw_wstring iw_rename_format(iw_arena* a, iw_wstring templ, iw_wstring original, int32_t position)
{
	iw_wstring out = {NULL, 0};
	const bool negative = position < 0;
	const uint32_t magnitude = negative ? (uint32_t)(-(int64_t)position) : (uint32_t)position;

	/* Measure, then write: a run of '#' is the number zero-padded to the run's width (as "%0*d"). */
	size_t total = 0;
	for (size_t i = 0; i < templ.len;)
	{
		if (templ.p[i] == L'#')
		{
			size_t run = 0;
			while (i + run < templ.len && templ.p[i + run] == L'#') ++run;
			size_t digits = 1;
			for (uint32_t v = magnitude; v >= 10; v /= 10) ++digits;
			const size_t need = (negative ? 1 : 0) + digits;
			total += need > run ? need : run;
			i += run;
		}
		else
		{
			total += templ.p[i] == L'?' ? original.len : 1;
			++i;
		}
	}

	wchar_t* text = (wchar_t*)iw_arena_array(a, total + 1, sizeof(wchar_t), sizeof(wchar_t));
	if (text == NULL) return out;

	size_t at = 0;
	for (size_t i = 0; i < templ.len;)
	{
		if (templ.p[i] == L'#')
		{
			size_t run = 0;
			while (i + run < templ.len && templ.p[i + run] == L'#') ++run;
			wchar_t digits[16];
			size_t n = 0;
			uint32_t v = magnitude;
			do
			{
				digits[n++] = (wchar_t)(L'0' + v % 10);
				v /= 10;
			} while (v != 0);
			const size_t sign = negative ? 1 : 0;
			const size_t width = n + sign > run ? n + sign : run;
			for (size_t pad = width - n - sign; pad != 0; --pad) text[at++] = L'0';
			if (negative) text[at++] = L'-';
			while (n != 0) text[at++] = digits[--n];
			i += run;
		}
		else
		{
			if (templ.p[i] == L'?')
			{
				for (size_t k = 0; k < original.len; ++k) text[at++] = original.p[k];
			}
			else
			{
				text[at++] = templ.p[i];
			}
			++i;
		}
	}
	text[at] = 0;
	out = iw_wstring_make(text, at);
	return out;
}

bool iw_rename_name_usable(iw_wstring name)
{
	static const wchar_t forbidden[] = L"\\/:*?\"<>|";
	static const wchar_t device_digits[] = L"123456789\u00b9\u00b2\u00b3";
	static const wchar_t* const devices[] = {L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$"};

	if (name.len == 0 || name.len > 215) return false;
	for (size_t i = 0; i < name.len; ++i)
	{
		if (wcschr(forbidden, name.p[i]) != NULL && name.p[i] != 0) return false;
		if (name.p[i] < L' ') return false;
	}
	if (name.p[name.len - 1] == L'.' || name.p[name.len - 1] == L' ') return false;

	/* The device name is the text before the first dot, without its trailing spaces. */
	size_t device_len = 0;
	while (device_len < name.len && name.p[device_len] != L'.') ++device_len;
	while (device_len > 0 && name.p[device_len - 1] == L' ') --device_len;
	const iw_wstring device = iw_wstring_make(name.p, device_len);

	for (size_t i = 0; i < sizeof devices / sizeof devices[0]; ++i)
	{
		if (iw_wstring_eq_ci(device, iw_wstring_cstr(devices[i]))) return false;
	}

	/* COM1 to COM9 and LPT1 to LPT9, with a superscript digit too. */
	if (device.len == 4 &&
	    (iw_wstring_eq_ci(iw_wstring_sub(device, 0, 3), IW_WSTR("COM")) ||
	     iw_wstring_eq_ci(iw_wstring_sub(device, 0, 3), IW_WSTR("LPT"))) &&
	    wcschr(device_digits, device.p[3]) != NULL)
	{
		return false;
	}
	return true;
}

void iw_rename_split_name(iw_wstring name, iw_wstring* base, iw_wstring* ext)
{
	const iw_wstring leaf = rename_leaf(name);
	size_t dot = leaf.len;
	while (dot > 0 && leaf.p[dot - 1] != L'.') --dot;
	if (dot > 1)
	{
		*base = iw_wstring_make(leaf.p, dot - 1);
		*ext = iw_wstring_make(leaf.p + dot - 1, leaf.len - (dot - 1));
	}
	else
	{
		*base = leaf;
		*ext = iw_wstring_make(leaf.p + leaf.len, 0);
	}
}

iw_wstring iw_rename_join(iw_arena* a, iw_wstring base, iw_wstring ext)
{
	iw_wstring out = {NULL, 0};
	if (ext.len == 0) return rename_copy(a, base);
	const bool dotted = ext.p[0] == L'.';
	const size_t total = base.len + (dotted ? 0 : 1) + ext.len;
	wchar_t* text = (wchar_t*)iw_arena_array(a, total + 1, sizeof(wchar_t), sizeof(wchar_t));
	if (text == NULL) return out;
	size_t at = 0;
	for (size_t i = 0; i < base.len; ++i) text[at++] = base.p[i];
	if (!dotted) text[at++] = L'.';
	for (size_t i = 0; i < ext.len; ++i) text[at++] = ext.p[i];
	text[at] = 0;
	return iw_wstring_make(text, at);
}

/* ---- The plan -------------------------------------------------------------------------------------------------------------- */

iw_status iw_rename_plan_begin(iw_rename_plan* plan, const iw_wstring* paths, size_t count)
{
	plan->items = NULL;
	plan->count = 0;
	iw_arena_init_growable(&plan->arena, 0);
	if (count == 0) return IW_OK;

	plan->items = (iw_rename_item*)iw_arena_array(&plan->arena, count, sizeof(iw_rename_item), sizeof(void*));
	if (plan->items == NULL) return IW_RESOURCE_LIMIT;
	for (size_t i = 0; i < count; ++i)
	{
		iw_rename_item* item = &plan->items[i];
		memset(item, 0, sizeof *item);
		item->path = rename_copy(&plan->arena, paths[i]);
		const iw_wstring folder = rename_parent(paths[i]);
		const iw_wstring leaf = rename_leaf(paths[i]);
		item->folder = rename_copy(&plan->arena, folder);
		item->name = rename_copy(&plan->arena, leaf);
		iw_wstring stem;
		iw_wstring ext;
		rename_stem_and_extension(leaf, &stem, &ext);
		item->base = rename_copy(&plan->arena, stem);
		item->ext = rename_copy(&plan->arena, ext);
		if (item->path.p == NULL || item->folder.p == NULL || item->name.p == NULL || item->base.p == NULL ||
		    item->ext.p == NULL)
		{
			iw_rename_plan_free(plan);
			return IW_RESOURCE_LIMIT;
		}
		plan->count = i + 1;
	}
	return IW_OK;
}

void iw_rename_plan_free(iw_rename_plan* plan)
{
	iw_arena_free(&plan->arena);
	plan->items = NULL;
	plan->count = 0;
}

/* The shell-free part of the path test: a drive path, or a UNC path, without characters a file name cannot have (IsShellFilePath). */
static bool rename_is_file_path(iw_wstring path)
{
	if (path.len < 3) return false;
	for (size_t i = 0; i < path.len; ++i)
	{
		const wchar_t c = path.p[i];
		if (c == L'*' || c == L'?' || c == L'\"' || c == L'<' || c == L'>' || c == L'|' || c == L'\r' || c == L'\n')
			return false;
	}
	if (path.p[0] == L'\\' && path.p[1] == L'\\')
	{
		if (path.p[2] == L'.') return false;
		for (size_t i = 0; i < path.len; ++i)
		{
			if (path.p[i] == L':') return false;
		}
		return true;
	}
	const wchar_t drive = path.p[0];
	if (!((drive >= L'A' && drive <= L'Z') || (drive >= L'a' && drive <= L'z'))) return false;
	if (path.p[1] != L':' || path.p[2] != L'\\') return false;
	for (size_t i = 2; i < path.len; ++i)
	{
		if (path.p[i] == L':') return false;
	}
	return true;
}

/* The full path of a name in its folder (IW::Path::Combine): the name after a backslash, unless the folder already ends with one. */
static iw_wstring rename_combine(iw_arena* a, iw_wstring folder, iw_wstring name)
{
	iw_wstring out = {NULL, 0};
	const bool slashed = folder.len != 0 && (folder.p[folder.len - 1] == L'\\' || folder.p[folder.len - 1] == L'/');
	const size_t total = folder.len + (slashed ? 0 : 1) + name.len;
	wchar_t* text = (wchar_t*)iw_arena_array(a, total + 1, sizeof(wchar_t), sizeof(wchar_t));
	if (text == NULL) return out;
	size_t at = 0;
	for (size_t i = 0; i < folder.len; ++i) text[at++] = folder.p[i];
	if (!slashed) text[at++] = L'\\';
	for (size_t i = 0; i < name.len; ++i) text[at++] = name.p[i];
	text[at] = 0;
	return iw_wstring_make(text, at);
}

/* A name that differs from the file's own name only in case is unchanged (RenameCopyUnchanged). */
static bool rename_unchanged(const iw_rename_item* item)
{
	return rename_eq_ci(item->new_name, item->name);
}

iw_status iw_rename_plan_build(iw_rename_plan* plan, iw_wstring templ, int32_t start)
{
	int32_t position = start;
	for (size_t i = 0; i < plan->count; ++i)
	{
		iw_rename_item* item = &plan->items[i];
		const iw_wstring formatted = iw_rename_format(&plan->arena, templ, item->base, position++);
		if (formatted.p == NULL) return IW_RESOURCE_LIMIT;
		item->new_name = iw_rename_join(&plan->arena, formatted, item->ext);
		item->problem = iw_wstring_make(NULL, 0);
		if (item->new_name.p == NULL) return IW_RESOURCE_LIMIT;
	}

	for (size_t i = 0; i < plan->count; ++i)
	{
		iw_rename_item* item = &plan->items[i];
		if (!rename_is_file_path(item->path))
		{
			item->problem = IW_WSTR("Not a file system path");
		}
		else if (item->new_name.len == 0 || iw_wstring_eq(item->new_name, item->ext))
		{
			item->problem = IW_WSTR("No name");
		}
		else if (!iw_rename_name_usable(item->new_name))
		{
			item->problem = IW_WSTR("Not a usable file name");
		}
		else if (!rename_unchanged(item))
		{
			for (size_t j = 0; j < plan->count; ++j)
			{
				const iw_rename_item* other = &plan->items[j];
				if (other != item && rename_eq_ci(item->folder, other->folder) &&
				    rename_eq_ci(item->new_name, other->new_name))
				{
					item->problem = IW_WSTR("Two files would get this name");
					break;
				}
			}
			if (item->problem.len != 0) continue;

			iw_arena scratch;
			iw_arena_init_growable(&scratch, 0);
			const iw_wstring to = rename_combine(&scratch, item->folder, item->new_name);
			const iw_wstring to_z = iw_arena_wstring(&scratch, to);
			if (to_z.p == NULL)
			{
				iw_arena_free(&scratch);
				return IW_RESOURCE_LIMIT;
			}
			const DWORD attributes = GetFileAttributesW(to_z.p);
			if (attributes != INVALID_FILE_ATTRIBUTES) item->problem = IW_WSTR("That name is already in use");
			else if (GetLastError() != ERROR_FILE_NOT_FOUND) item->problem = IW_WSTR("Cannot check this destination");
			iw_arena_free(&scratch);
		}
	}
	return IW_OK;
}

bool iw_rename_plan_ready(const iw_rename_plan* plan)
{
	size_t changed = 0;
	for (size_t i = 0; i < plan->count; ++i)
	{
		const iw_rename_item* item = &plan->items[i];
		if (item->problem.len != 0) return false;
		if (!rename_unchanged(item)) ++changed;
	}
	return changed != 0;
}

iw_status iw_rename_plan_copy(iw_arena* a, const iw_rename_plan* plan, size_t* copied, iw_wstring* failed)
{
	*copied = 0;
	*failed = iw_wstring_make(NULL, 0);

	/* Nothing is copied while any name is a problem: the first such item names the failure. */
	for (size_t i = 0; i < plan->count; ++i)
	{
		const iw_rename_item* item = &plan->items[i];
		if (item->problem.len != 0)
		{
			*failed = item->name.len == 0 ? item->problem : item->name;
			return IW_FAILED;
		}
	}

	iw_wstring list = {NULL, 0};
	size_t list_len = 0;
	for (size_t i = 0; i < plan->count; ++i)
	{
		const iw_rename_item* item = &plan->items[i];
		if (rename_unchanged(item)) continue;

		iw_arena scratch;
		iw_arena_init_growable(&scratch, 0);
		const iw_wstring to = rename_combine(&scratch, item->folder, item->new_name);
		const iw_wstring from_z = iw_arena_wstring(&scratch, item->path);
		const iw_wstring to_z = iw_arena_wstring(&scratch, to);
		/* COPY_FILE_FAIL_IF_EXISTS: a late arrival is never replaced, and COPY_FILE_COPY_SYMLINK: a link is copied, not followed. */
		if (from_z.p != NULL && to_z.p != NULL &&
		    CopyFileExW(from_z.p, to_z.p, NULL, NULL, NULL, COPY_FILE_FAIL_IF_EXISTS | COPY_FILE_COPY_SYMLINK))
		{
			*copied += 1;
		}
		else
		{
			/* IW::AddToList: entries separated by ", ". */
			const size_t add = (list_len != 0 ? 2 : 0) + to.len;
			wchar_t* grown = (wchar_t*)iw_arena_array(a, list_len + add + 1, sizeof(wchar_t), sizeof(wchar_t));
			if (grown == NULL)
			{
				iw_arena_free(&scratch);
				return IW_RESOURCE_LIMIT;
			}
			if (list.len != 0) memcpy(grown, list.p, list_len * sizeof(wchar_t));
			size_t at = list_len;
			if (list_len != 0)
			{
				grown[at++] = L',';
				grown[at++] = L' ';
			}
			if (to.len != 0) memcpy(grown + at, to.p, to.len * sizeof(wchar_t));
			at += to.len;
			grown[at] = 0;
			list = iw_wstring_make(grown, at);
			list_len = at;
		}
		iw_arena_free(&scratch);
	}
	*failed = list;
	return IW_OK;
}

iw_status iw_rename_item_shell(HWND owner, IShellFolder* folder, LPCITEMIDLIST child, iw_wstring name,
                               LPITEMIDLIST* renamed)
{
	iw_arena scratch;
	iw_arena_init_growable(&scratch, 0);
	const iw_wstring name_z = iw_arena_wstring(&scratch, name);
	*renamed = NULL;
	if (name_z.p == NULL)
	{
		iw_arena_free(&scratch);
		return IW_RESOURCE_LIMIT;
	}

	LPITEMIDLIST out = NULL;
	const HRESULT hr = IShellFolder_SetNameOf(folder, owner, child, name_z.p,
	                                          (SHGDNF)(SHGDN_INFOLDER | SHGDN_FORPARSING), &out);
	iw_arena_free(&scratch);
	if (FAILED(hr)) return IW_FAILED;
	*renamed = out;
	return IW_OK;
}
