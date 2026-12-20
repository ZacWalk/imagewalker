/* ImageWalker 2.0, 2.2 and 2.3 in C: files, publication, stamps and paths.

   Reading and writing use dd.h's reader table, dd_file_reader, so one reader serves libfiles and the application: the
   program calls the C APIs directly, with no wrapper between. Writes go to a temporary file beside the destination and are
   published the way the legacy releases published them: without replacing anything, except an in-place save, which
   pins the original, checks it is the file that was read and keeps it under a backup name. The rules are in
   docs/design.md, "Saving without loss". Implementations are in iw_file.c. */

#ifndef IW_FILE_H
#define IW_FILE_H

#include "iw_base.h"
#include "iw_sys.h"
#include "iw_text.h"
#include "iw_work.h"

#include "dd.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- Reading a file ----------------------------------------------------------------------------------------------- */

#define IW_FILE_WINDOW_BYTES (64 * 1024)

/* A read-only file: positional reads through one window of IW_FILE_WINDOW_BYTES. The window is a member, so a reader
   lives in an arena or in app, never on a stack; the stream's ctx points at the reader, so it must not move while open.
   Not shared between threads. */
typedef struct iw_file_reader
{
	HANDLE file;
	uint64_t size;
	uint64_t window_start; /* the file offset of window[0] */
	size_t window_len;     /* bytes held in window */
	iw_error last_error;   /* set when a read fails */
	dd_file_reader stream; /* the table over this reader */
	uint8_t window[IW_FILE_WINDOW_BYTES];
} iw_file_reader;

/* Opens path for reading, sharing reads only, as the legacy releases did. Returns IW_FAILED or IW_ACCESS_DENIED and leaves
   the reader closed when it cannot. */
iw_status iw_file_reader_open(iw_file_reader* reader, iw_wstring path);
void iw_file_reader_close(iw_file_reader* reader);

/* ---- Stamps: what a save checks before it replaces a file -------------------------------------------------------- */

/* A file's identity, size and times at the moment it was read or approved, and (when asked) the SHA-256 of its bytes.
   An in-place save compares the file on disk with the stamp taken at load: any difference refuses the write (IW_CHANGED).
   When both stamps carry a digest, the change time is not compared, since a read can change it on NTFS, and the digest
   decides. */
typedef struct iw_file_stamp
{
	uint32_t volume;
	uint32_t index_high;
	uint32_t index_low;
	uint64_t size;
	int64_t last_write;
	int64_t change_time;
	uint8_t digest[32];
	bool has_digest;
	bool valid; /* a stamp was taken; a directory, a reparse point or a file without an identity is not stamped */
} iw_file_stamp;

/* Takes the stamp of a file, reading the bytes for the digest when with_digest is set. */
iw_status iw_file_stamp_take(iw_file_stamp* stamp, iw_wstring path, bool with_digest);
/* The identity, size and times must match. The change time is compared only when the stamps do not both carry a digest. */
bool iw_file_stamp_equal(const iw_file_stamp* a, const iw_file_stamp* b);

/* ---- Writing a file: a temporary beside the destination, then published ------------------------------------------- */

/* The output of an encoder or a copy. Bytes go to the temporary through iw_file_temp_write, or through stream, which is
   what libfiles writes through. Commit publishes the temporary under the destination's name and closes it; a commit that
   fails, or iw_file_temp_abort, deletes the temporary, so the destination is never left half written.

   Two modes. iw_file_temp_create publishes without replacing: a destination that appears before the commit gives IW_EXISTS.
   iw_file_temp_create_replacing (an in-place save) publishes over the destination, but only when it is still the file that
   expected describes; the original is then kept under "<stem>-original<ext>" (with " (n)" for the first free name), and it
   is restored if the publication fails. Whichever mode, commit gives IW_CANCELLED, and writes nothing, when the progress
   callbacks ask to stop before it.

   A temporary holds an arena of its own for its paths and frees it at commit or abort. It is not shared between threads,
   and it is zero-initialised (iw_file_temp temp = {0}) before its first create. */
typedef struct iw_file_temp
{
	HANDLE file;             /* the temporary, open for writing; null when closed */
	dd_file_writer stream;   /* the table over the temporary, for libfiles to write through */
	uint64_t position;       /* where iw_file_temp_write puts the next bytes */
	DWORD write_error;       /* the first failed write: sticky, and the commit then fails with it */
	bool capture_stamp;      /* the commit takes the published file's stamp, with its digest, into committed */
	bool replacing;          /* the commit replaces an existing file, which must still be the one expected */
	iw_file_stamp expected;  /* replacing: the destination's stamp and digest when it was read or approved */
	iw_file_stamp committed; /* valid after a commit that captured the stamp */
	bool owns_temp;          /* the temporary exists and is ours to delete */
	iw_arena arena;          /* the paths below: each is copied into it, so the caller's strings need not last */
	iw_wstring temp_path;
	iw_wstring target_path;
	iw_error error; /* why create or commit failed */
} iw_file_temp;

/* Creates a temporary for destination in its folder, named <folder>\<prefix>{GUID}.tmp: documents use ".iw-output-", the
   screenshot writer ".iw-capture-". capture_stamp asks the commit for the published file's stamp. */
iw_status iw_file_temp_create(iw_file_temp* temp, iw_wstring destination, iw_wstring prefix, bool capture_stamp);
/* A temporary that replaces destination, which must still be the file expected describes. Always captures the stamp. */
iw_status iw_file_temp_create_replacing(iw_file_temp* temp, iw_wstring destination, const iw_file_stamp* expected);
/* Appends bytes to the temporary. False after the first failed write: the commit then fails too. */
bool iw_file_temp_write(iw_file_temp* temp, iw_view_u8 bytes);
/* Flushes, captures the stamp when asked, and publishes. progress.cancelled may be null. */
iw_status iw_file_temp_commit(iw_file_temp* temp, iw_progress progress);
void iw_file_temp_abort(iw_file_temp* temp);

/* ---- Paths --------------------------------------------------------------------------------------------------------- */

/* Results are copied into the arena and NUL-terminated, so their p can go straight to a system call. The functions that
   return views (file_name, extension, stem, parent) borrow path. */

/* dir and name joined with a backslash, unless dir already ends with one or a slash. */
iw_wstring iw_path_join(iw_arena* a, iw_wstring dir, iw_wstring name);
/* A sibling of path in its folder: "<folder>\<prefix>{GUID}.tmp", with a new GUID. Empty when no GUID can be made. */
iw_wstring iw_path_temporary_sibling(iw_arena* a, iw_wstring path, iw_wstring prefix);
/* The name after the last backslash or slash, or the whole path. */
iw_wstring iw_path_file_name(iw_wstring path);
/* The extension with its dot, as std::filesystem gives it: empty when the name has no dot, or only a leading one. */
iw_wstring iw_path_extension(iw_wstring path);
/* The name without its extension. */
iw_wstring iw_path_stem(iw_wstring path);
/* The folder the path names, without a trailing backslash; empty when the path names none. */
iw_wstring iw_path_parent(iw_wstring path);
/* The first of "<stem><suffix><ext>", "<stem><suffix> (2)<ext>" ... (up to limit names) in path's folder that does not
   exist. Empty when every name up to limit exists, or when a probe fails for another reason than the name being absent:
   the legacy RotatedCopyPath. */
iw_wstring iw_path_free_copy(iw_arena* a, iw_wstring path, iw_wstring suffix, uint32_t limit);
/* Whether a file or folder exists at path. */
bool iw_path_exists(iw_wstring path);
/* The form the file system accepts beyond MAX_PATH: "\\?\" in front, or "\\?\UNC\" in front of a network path. */
iw_wstring iw_path_extended(iw_arena* a, iw_wstring path);
/* The absolute form of path: a relative path is taken from the current folder. */
iw_wstring iw_path_absolute(iw_arena* a, iw_wstring path);
/* The executable's full path, its folder without a trailing backslash, and its file name without the extension. */
iw_wstring iw_module_path(iw_arena* a);
iw_wstring iw_module_dir(iw_arena* a);
iw_wstring iw_module_stem(iw_arena* a);

#ifdef __cplusplus
}
#endif

#endif
