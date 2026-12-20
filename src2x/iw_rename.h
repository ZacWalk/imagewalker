/* ImageWalker 2.0, 2.2 and 2.3 in C: renaming - a selected file's name, and the renamed copies a batch makes of the selection.

   The legacy single rename (CRenameDlg, ViewRenameDlg.h), the copy planner (RenameCopies.h: FormatRenameName, IsRenameCopyName,
   BuildRenamePlan, CopyRenamePlan) and CRenameSelected::Rename are ported with their rules. A batch never replaces a file: a copy
   is made only when its destination is free, and every name is checked before anything is copied. The dialogs are WP10's; this
   module has the logic they call. The implementation is iw_rename.c. */

#ifndef IW_RENAME_H
#define IW_RENAME_H

#include "iw_base.h"
#include "iw_sys.h"
#include "iw_text.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <shlobj.h>
#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* One file of a batch: where it is and the name the template gives it. problem is empty when the new name can be used. Its strings
   are in the plan's arena. */
typedef struct iw_rename_item
{
	iw_wstring folder;   /* the file's folder, without a trailing backslash */
	iw_wstring path;     /* the file's path */
	iw_wstring name;     /* the file name: base and extension */
	iw_wstring base;     /* the name without its extension (std::filesystem's stem) */
	iw_wstring ext;      /* the extension with its dot, or empty (std::filesystem's extension) */
	iw_wstring new_name; /* the copy's name */
	iw_wstring problem;  /* why the name cannot be used, as the dialog shows it; empty when it can */
} iw_rename_item;

typedef struct iw_rename_plan
{
	iw_rename_item* items;
	size_t count;
	iw_arena arena; /* the plan's strings */
} iw_rename_plan;

/* The name a template gives an original base name at position (FormatRenameName): a run of '#' is the number, zero-padded to the
   run's width; '?' is the original base name; other characters are copied. The text is copied into a. */
iw_wstring iw_rename_format(iw_arena* a, iw_wstring templ, iw_wstring original, int32_t position);
/* Whether a name can be the name of a file (IsRenameCopyName): 1 to 215 characters, none of \ / : * ? " < > |, no control characters,
   not ending in a dot or a space, and not a device name (CON, PRN, AUX, NUL, CONIN$, CONOUT$, COM1 to COM9, LPT1 to LPT9, with a
   superscript digit too). */
bool iw_rename_name_usable(iw_wstring name);
/* Splits a file name at its last dot, as CRenameDlg does: the dot must not be the first character. The parts are views of name. */
void iw_rename_split_name(iw_wstring name, iw_wstring* base, iw_wstring* ext);
/* Joins a base and an extension; an extension without a dot gets one (CRenameDlg::GetFileName). */
iw_wstring iw_rename_join(iw_arena* a, iw_wstring base, iw_wstring ext);
/* Builds a plan for paths (CRenameSelected::Rename): each path is split into its folder, its stem and its extension as
   std::filesystem gives them. Returns IW_FAILED for a path that has no folder. */
iw_status iw_rename_plan_begin(iw_rename_plan* plan, const iw_wstring* paths, size_t count);
void iw_rename_plan_free(iw_rename_plan* plan);
/* Gives every item its new name from template, numbering from start (BuildRenamePlan), and the problems that stop it: a path that is
   not on a drive, a name that is empty or not usable, two items that would get one name, a name already in use, and a destination that
   cannot be checked. */
iw_status iw_rename_plan_build(iw_rename_plan* plan, iw_wstring templ, int32_t start);
/* Whether the plan has no problem and at least one copy to make. */
bool iw_rename_plan_ready(const iw_rename_plan* plan);
/* Copies every file whose name changes to its new name in its own folder, without replacing anything (CopyRenamePlan). When a problem
   stops the plan, nothing is copied: *failed names the first such item. Otherwise *copied counts the copies made and *failed lists the
   copies that failed, separated by ", ". Originals stay in place. */
iw_status iw_rename_plan_copy(iw_arena* a, const iw_rename_plan* plan, size_t* copied, iw_wstring* failed);

/* Renames one item in its folder to name, which is its new file name (the shell's SetNameOf with SHGDN_INFOLDER | SHGDN_FORPARSING).
   The shell refuses a name that is taken, so no file is replaced. *renamed receives the item's new PIDL, freed with iw_pidl_free. */
iw_status iw_rename_item_shell(HWND owner, IShellFolder* folder, LPCITEMIDLIST child, iw_wstring name,
                               LPITEMIDLIST* renamed);

#ifdef __cplusplus
}
#endif

#endif
