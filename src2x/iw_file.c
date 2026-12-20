/* ImageWalker 2.0, 2.2 and 2.3 in C: files, publication, stamps and paths. The contract is iw_file.h. The publication rules
   are the legacy FileStreams.h's CFileTemp and file_publication.h, ported step for step: a no-replace rename of the open
   temporary, and an in-place commit that pins the original by handle, checks it, moves it aside and puts the temporary in
   its place. */

#include "iw_file.h"

#include <bcrypt.h>
#include <objbase.h>

#include <string.h>
#include <wchar.h>

/* The largest single transfer: well below the 4 GiB a ReadFile or WriteFile count can hold. */
#define IW_FILE_IO_CHUNK ((DWORD)0x10000000)
#define IW_FILE_DIGEST_CHUNK ((size_t)64 * 1024)
#define IW_FILE_MAX_COPIES 1000
#define IW_FILE_MAX_PATH_CHARS 32768

static bool is_separator(wchar_t c)
{
	return c == L'\\' || c == L'/';
}

/* The error code of the last call, or fallback when the call failed without one. */
static DWORD error_or(DWORD fallback)
{
	const DWORD code = GetLastError();
	return code != ERROR_SUCCESS ? code : fallback;
}

/* Copies message into error with status. */
static void set_error(iw_error* error, iw_status status, const char* message)
{
	size_t n = strlen(message);
	if (n > sizeof error->text - 1) n = sizeof error->text - 1;
	memcpy(error->text, message, n);
	error->text[n] = '\0';
	error->status = status;
}

/* Joins parts into one NUL-terminated copy in a. An empty result is {NULL, 0} when the arena refuses it. */
static iw_wstring path_concat(iw_arena* a, const iw_wstring* parts, size_t count)
{
	iw_wstring empty = {NULL, 0};
	size_t total = 0;
	for (size_t i = 0; i < count; ++i)
	{
		if (!iw_add_size(total, parts[i].len, &total)) return empty;
	}
	wchar_t* p = iw_arena_array(a, total + 1, sizeof(wchar_t), _Alignof(wchar_t));
	if (p == NULL) return empty;
	size_t at = 0;
	for (size_t i = 0; i < count; ++i)
	{
		if (parts[i].len != 0) memcpy(p + at, parts[i].p, parts[i].len * sizeof(wchar_t));
		at += parts[i].len;
	}
	p[total] = 0;
	return iw_wstring_make(p, total);
}

static iw_wstring path_copy(iw_arena* a, iw_wstring s)
{
	return path_concat(a, &s, 1);
}

/* dir and name joined with a backslash, unless dir already ends with a separator. */
static iw_wstring join_path(iw_arena* a, iw_wstring dir, iw_wstring name)
{
	if (dir.len == 0) return path_copy(a, name);
	if (is_separator(dir.p[dir.len - 1]))
	{
		const iw_wstring parts[2] = {dir, name};
		return path_concat(a, parts, 2);
	}
	const iw_wstring parts[3] = {dir, IW_WSTR("\\"), name};
	return path_concat(a, parts, 3);
}

/* The name a copy takes: nothing for the first, then " (2)", " (3)" and so on. */
static iw_wstring copy_index_text(iw_arena* a, uint32_t index)
{
	iw_wstring empty = {NULL, 0};
	if (index <= 1) return empty;
	wchar_t digits[12];
	size_t n = 0;
	uint32_t value = index;
	do
	{
		digits[n++] = (wchar_t)(L'0' + value % 10);
		value /= 10;
	} while (value != 0);
	wchar_t text[16];
	size_t len = 0;
	text[len++] = L' ';
	text[len++] = L'(';
	while (n != 0) text[len++] = digits[--n];
	text[len++] = L')';
	return path_copy(a, iw_wstring_make(text, len));
}

/* path's folder joined with "<stem><suffix><copy index><extension>", copied into a. */
static iw_wstring numbered_path(iw_arena* a, iw_wstring path, iw_wstring suffix, uint32_t index)
{
	const iw_wstring parent = iw_path_parent(path);
	const iw_wstring stem = iw_path_stem(path);
	const iw_wstring extension = iw_path_extension(path);
	const iw_wstring index_text = copy_index_text(a, index);
	const iw_wstring parts[4] = {stem, suffix, index_text, extension};
	const iw_wstring name = path_concat(a, parts, 4);
	if (name.p == NULL) return name;
	return join_path(a, parent, name);
}

/* Reads up to len bytes at offset, through the handle's own offsets, so the file pointer does not move. Short at the end
   of the file; error is set when a read fails. */
static size_t file_read_at(HANDLE file, uint64_t offset, uint8_t* dst, size_t len, DWORD* error)
{
	size_t total = 0;
	*error = ERROR_SUCCESS;
	while (total < len)
	{
		OVERLAPPED ov;
		memset(&ov, 0, sizeof ov);
		const uint64_t at = offset + total;
		ov.Offset = (DWORD)(at & UINT32_MAX);
		ov.OffsetHigh = (DWORD)(at >> 32);
		const size_t want = len - total;
		const DWORD chunk = want > IW_FILE_IO_CHUNK ? IW_FILE_IO_CHUNK : (DWORD)want;
		DWORD got = 0;
		if (!ReadFile(file, dst + total, chunk, &got, &ov))
		{
			const DWORD code = GetLastError();
			if (code != ERROR_HANDLE_EOF) *error = code;
			break;
		}
		if (got == 0) break;
		total += got;
	}
	return total;
}

/* Writes all of src at offset through the handle's own offsets. */
static bool file_write_at(HANDLE file, uint64_t offset, const uint8_t* src, size_t len, DWORD* error)
{
	size_t total = 0;
	while (total < len)
	{
		OVERLAPPED ov;
		memset(&ov, 0, sizeof ov);
		const uint64_t at = offset + total;
		ov.Offset = (DWORD)(at & UINT32_MAX);
		ov.OffsetHigh = (DWORD)(at >> 32);
		const size_t want = len - total;
		const DWORD chunk = want > IW_FILE_IO_CHUNK ? IW_FILE_IO_CHUNK : (DWORD)want;
		DWORD put = 0;
		if (!WriteFile(file, src + total, chunk, &put, &ov) || put == 0)
		{
			*error = error_or(ERROR_WRITE_FAULT);
			return false;
		}
		total += put;
	}
	return true;
}

/* Hashes the whole file with SHA-256 through its handle, polling progress between chunks. */
static iw_status file_digest_hash(BCRYPT_HASH_HANDLE hash, HANDLE file, iw_progress progress, uint8_t* chunk)
{
	LARGE_INTEGER size;
	size.QuadPart = 0;
	if (!GetFileSizeEx(file, &size)) return IW_FAILED;
	const uint64_t total = (uint64_t)size.QuadPart;
	uint64_t offset = 0;
	while (offset < total)
	{
		if (progress.cancelled != NULL && progress.cancelled(progress.ctx)) return IW_CANCELLED;
		const uint64_t left = total - offset;
		const size_t want = left > IW_FILE_DIGEST_CHUNK ? IW_FILE_DIGEST_CHUNK : (size_t)left;
		DWORD error = ERROR_SUCCESS;
		const size_t got = file_read_at(file, offset, chunk, want, &error);
		if (got == 0) return IW_FAILED;
		if (!BCRYPT_SUCCESS(BCryptHashData(hash, chunk, (ULONG)got, 0))) return IW_FAILED;
		offset += got;
	}
	return IW_OK;
}

static iw_status file_digest(HANDLE file, iw_progress progress, uint8_t digest[32])
{
	iw_arena scratch;
	iw_arena_init_growable(&scratch, IW_FILE_DIGEST_CHUNK);
	uint8_t* chunk = iw_arena_array(&scratch, IW_FILE_DIGEST_CHUNK, 1, 1);
	BCRYPT_ALG_HANDLE algorithm = NULL;
	BCRYPT_HASH_HANDLE hash = NULL;
	iw_status status = IW_FAILED;
	if (chunk != NULL && BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, NULL, 0)) &&
	    BCRYPT_SUCCESS(BCryptCreateHash(algorithm, &hash, NULL, 0, NULL, 0, 0)))
	{
		status = file_digest_hash(hash, file, progress, chunk);
		if (status == IW_OK && !BCRYPT_SUCCESS(BCryptFinishHash(hash, digest, 32, 0))) status = IW_FAILED;
	}
	if (hash != NULL) BCryptDestroyHash(hash);
	if (algorithm != NULL) BCryptCloseAlgorithmProvider(algorithm, 0);
	iw_arena_free(&scratch);
	return status;
}

/* The stamp of an open file. A directory, a reparse point or a file without an identity is refused. */
static iw_status stamp_of_handle(iw_file_stamp* stamp, HANDLE file, bool with_digest)
{
	BY_HANDLE_FILE_INFORMATION info;
	FILE_BASIC_INFO basic;
	memset(&info, 0, sizeof info);
	memset(&basic, 0, sizeof basic);
	memset(stamp, 0, sizeof *stamp);
	if (!GetFileInformationByHandle(file, &info) ||
	    !GetFileInformationByHandleEx(file, FileBasicInfo, &basic, sizeof basic))
		return IW_FAILED;
	if ((info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0 ||
	    (info.nFileIndexHigh == 0 && info.nFileIndexLow == 0))
		return IW_FAILED;
	stamp->volume = info.dwVolumeSerialNumber;
	stamp->index_high = info.nFileIndexHigh;
	stamp->index_low = info.nFileIndexLow;
	stamp->size = ((uint64_t)info.nFileSizeHigh << 32) | info.nFileSizeLow;
	stamp->last_write = basic.LastWriteTime.QuadPart;
	stamp->change_time = basic.ChangeTime.QuadPart;
	stamp->valid = true;
	if (!with_digest) return IW_OK;
	const iw_progress none = {NULL, NULL, NULL};
	const iw_status status = file_digest(file, none, stamp->digest);
	if (status != IW_OK)
	{
		memset(stamp, 0, sizeof *stamp);
		return status;
	}
	stamp->has_digest = true;
	return IW_OK;
}

/* ---- Reading a file ------------------------------------------------------------------------------------------------ */

static uint64_t reader_stream_size(void* ctx)
{
	const iw_file_reader* reader = ctx;
	return reader->size;
}

/* Serves reads from the window, which is refilled from the file where the read is not inside it. */
static dd_status reader_stream_read_at(void* ctx, uint64_t offset, dd_slice_u8 dst, size_t* got)
{
	iw_file_reader* reader = ctx;
	size_t total = 0;
	*got = 0;
	while (total < dst.len && offset + total < reader->size)
	{
		const uint64_t at = offset + total;
		if (at < reader->window_start || at - reader->window_start >= reader->window_len)
		{
			DWORD error = ERROR_SUCCESS;
			reader->window_start = at;
			reader->window_len = file_read_at(reader->file, at, reader->window, IW_FILE_WINDOW_BYTES, &error);
			if (error != ERROR_SUCCESS)
			{
				iw_error_from_system(&reader->last_error, error);
				*got = total;
				return DD_IO;
			}
			if (reader->window_len == 0) break;
		}
		const size_t inside = (size_t)(at - reader->window_start);
		size_t n = reader->window_len - inside;
		if (n > dst.len - total) n = dst.len - total;
		memcpy(dst.p + total, reader->window + inside, n);
		total += n;
	}
	*got = total;
	return DD_OK;
}

iw_status iw_file_reader_open(iw_file_reader* reader, iw_wstring path)
{
	reader->file = NULL;
	reader->size = 0;
	reader->window_start = 0;
	reader->window_len = 0;
	reader->last_error.status = IW_OK;
	reader->last_error.text[0] = '\0';
	reader->stream.ctx = reader;
	reader->stream.size = reader_stream_size;
	reader->stream.read_at = reader_stream_read_at;

	iw_arena scratch;
	iw_arena_init_growable(&scratch, 1024);
	const iw_wstring full = iw_path_extended(&scratch, iw_path_absolute(&scratch, path));
	const HANDLE file = full.p != NULL ? CreateFileW(full.p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
	                                                 FILE_ATTRIBUTE_NORMAL, NULL)
	                                   : INVALID_HANDLE_VALUE;
	const DWORD open_error = file == INVALID_HANDLE_VALUE ? error_or(ERROR_FILE_NOT_FOUND) : ERROR_SUCCESS;
	iw_arena_free(&scratch);
	if (file == INVALID_HANDLE_VALUE) return iw_error_from_system(&reader->last_error, open_error);

	LARGE_INTEGER size;
	size.QuadPart = 0;
	if (!GetFileSizeEx(file, &size))
	{
		const DWORD size_error = error_or(ERROR_READ_FAULT);
		CloseHandle(file);
		return iw_error_from_system(&reader->last_error, size_error);
	}
	reader->file = file;
	reader->size = (uint64_t)size.QuadPart;
	return IW_OK;
}

void iw_file_reader_close(iw_file_reader* reader)
{
	if (reader->file != NULL) CloseHandle(reader->file);
	reader->file = NULL;
	reader->size = 0;
	reader->window_start = 0;
	reader->window_len = 0;
}

/* ---- Stamps --------------------------------------------------------------------------------------------------------- */

iw_status iw_file_stamp_take(iw_file_stamp* stamp, iw_wstring path, bool with_digest)
{
	memset(stamp, 0, sizeof *stamp);
	iw_arena scratch;
	iw_arena_init_growable(&scratch, 1024);
	const iw_wstring full = iw_path_extended(&scratch, iw_path_absolute(&scratch, path));
	const DWORD access = FILE_READ_ATTRIBUTES | (with_digest ? GENERIC_READ : 0);
	const HANDLE file = full.p != NULL
	                        ? CreateFileW(full.p, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
	                                      OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL)
	                        : INVALID_HANDLE_VALUE;
	iw_arena_free(&scratch);
	if (file == INVALID_HANDLE_VALUE) return IW_FAILED;
	const iw_status status = stamp_of_handle(stamp, file, with_digest);
	CloseHandle(file);
	return status;
}

bool iw_file_stamp_equal(const iw_file_stamp* a, const iw_file_stamp* b)
{
	if (!a->valid || !b->valid) return false;
	if (a->volume != b->volume || a->index_high != b->index_high || a->index_low != b->index_low ||
	    a->size != b->size || a->last_write != b->last_write)
		return false;
	if (a->has_digest && b->has_digest) return memcmp(a->digest, b->digest, sizeof a->digest) == 0;
	return a->change_time == b->change_time;
}

/* ---- Writing a file ------------------------------------------------------------------------------------------------- */

static iw_status temp_fail(iw_file_temp* temp, DWORD code)
{
	const iw_status status = iw_error_from_system(&temp->error, code);
	iw_file_temp_abort(temp);
	return status;
}

/* Writes through the temporary's stream; the first failure is kept, and every later write refuses. */
static bool temp_write_bytes(iw_file_temp* temp, uint64_t offset, const uint8_t* p, size_t len)
{
	if (temp->write_error != ERROR_SUCCESS) return false;
	if (temp->file == NULL)
	{
		temp->write_error = ERROR_INVALID_HANDLE;
		return false;
	}
	if (file_write_at(temp->file, offset, p, len, &temp->write_error)) return true;
	if (temp->write_error == ERROR_SUCCESS) temp->write_error = ERROR_WRITE_FAULT;
	return false;
}

static dd_status temp_stream_write_at(void* ctx, uint64_t offset, dd_view_u8 src)
{
	return temp_write_bytes(ctx, offset, src.p, src.len) ? DD_OK : DD_IO;
}

static dd_status temp_stream_resize(void* ctx, uint64_t size)
{
	iw_file_temp* temp = ctx;
	if (temp->write_error != ERROR_SUCCESS) return DD_IO;
	if (temp->file == NULL)
	{
		temp->write_error = ERROR_INVALID_HANDLE;
		return DD_IO;
	}
	LARGE_INTEGER at;
	at.QuadPart = (LONGLONG)size;
	if (SetFilePointerEx(temp->file, at, NULL, FILE_BEGIN) && SetEndOfFile(temp->file)) return DD_OK;
	temp->write_error = error_or(ERROR_WRITE_FAULT);
	return DD_IO;
}

static dd_status temp_stream_flush(void* ctx)
{
	iw_file_temp* temp = ctx;
	if (temp->write_error != ERROR_SUCCESS) return DD_IO;
	if (temp->file != NULL && FlushFileBuffers(temp->file)) return DD_OK;
	temp->write_error = temp->file != NULL ? error_or(ERROR_WRITE_FAULT) : ERROR_INVALID_HANDLE;
	return DD_IO;
}

bool iw_file_temp_write(iw_file_temp* temp, iw_view_u8 bytes)
{
	if (!temp_write_bytes(temp, temp->position, bytes.p, bytes.len)) return false;
	temp->position += bytes.len;
	return true;
}

/* Renames an open file to name, which is not replaced when it exists (ERROR_ALREADY_EXISTS or ERROR_FILE_EXISTS). The name
   is copied into scratch with the FILE_RENAME_INFO that carries it. */
static DWORD rename_handle(HANDLE file, iw_wstring name, iw_arena* scratch)
{
	const size_t bytes = name.len * sizeof(wchar_t);
	const size_t size = sizeof(FILE_RENAME_INFO) + bytes;
	FILE_RENAME_INFO* info = iw_arena_alloc(scratch, size, _Alignof(FILE_RENAME_INFO));
	if (info == NULL) return ERROR_NOT_ENOUGH_MEMORY;
	info->ReplaceIfExists = FALSE;
	info->RootDirectory = NULL;
	info->FileNameLength = (DWORD)bytes;
	if (bytes != 0) memcpy(info->FileName, name.p, bytes);
	return SetFileInformationByHandle(file, FileRenameInfo, info, (DWORD)size) ? ERROR_SUCCESS : GetLastError();
}

/* Publishes the temporary under its name, which must not exist. */
static iw_status commit_new(iw_file_temp* temp)
{
	const iw_wstring target = iw_path_extended(&temp->arena, temp->target_path);
	const DWORD code = rename_handle(temp->file, target, &temp->arena);
	if (code == ERROR_SUCCESS) return IW_OK;
	if (code == ERROR_FILE_EXISTS || code == ERROR_ALREADY_EXISTS)
	{
		set_error(&temp->error, IW_EXISTS, "The file exists.");
		return IW_EXISTS;
	}
	return iw_error_from_system(&temp->error, code);
}

/* Writes "<prefix><path>" into the error text, the path cut to fit. */
static void set_error_with_path(iw_error* error, const char* prefix, iw_wstring path)
{
	size_t used = strlen(prefix);
	memcpy(error->text, prefix, used);
	const int room = (int)(sizeof error->text - used - 1);
	int bytes = path.len != 0
	                ? WideCharToMultiByte(CP_UTF8, 0, path.p, (int)path.len, error->text + used, room, NULL, NULL)
	                : 0;
	if (bytes == 0 && path.len != 0)
	{
		int units = room / 3;
		if (units > (int)path.len) units = (int)path.len;
		bytes = WideCharToMultiByte(CP_UTF8, 0, path.p, units, error->text + used, room, NULL, NULL);
		if (bytes < 0) bytes = 0;
	}
	used += (size_t)bytes;
	error->text[used] = '\0';
	error->status = IW_FAILED;
}

/* Replaces the destination with the temporary. The original is pinned by handle and must still be the file that was read
   or approved; it is moved aside under "<stem>-original<ext>", the first name free, then the temporary takes its place, and
   the original goes back if that fails. */
static iw_status commit_replacing(iw_file_temp* temp)
{
	const iw_wstring target = iw_path_extended(&temp->arena, temp->target_path);
	const HANDLE original = CreateFileW(target.p, GENERIC_READ | DELETE, FILE_SHARE_READ, NULL, OPEN_EXISTING,
	                                    FILE_FLAG_OPEN_REPARSE_POINT, NULL);
	if (original == INVALID_HANDLE_VALUE) return iw_error_from_system(&temp->error, error_or(ERROR_FILE_NOT_FOUND));

	BY_HANDLE_FILE_INFORMATION info;
	memset(&info, 0, sizeof info);
	if (!GetFileInformationByHandle(original, &info))
	{
		const DWORD code = error_or(ERROR_ACCESS_DENIED);
		CloseHandle(original);
		return iw_error_from_system(&temp->error, code);
	}
	if ((info.dwFileAttributes & FILE_ATTRIBUTE_READONLY) != 0)
	{
		CloseHandle(original);
		return iw_error_from_system(&temp->error, ERROR_ACCESS_DENIED);
	}

	iw_file_stamp seen;
	const bool stamped = stamp_of_handle(&seen, original, temp->expected.has_digest) == IW_OK;
	const bool matches = stamped && (!temp->expected.has_digest || seen.has_digest) &&
	                     iw_file_stamp_equal(&seen, &temp->expected);
	if (!matches)
	{
		CloseHandle(original);
		set_error(&temp->error, IW_CHANGED,
		          "That file changed after it was opened or approved. Save a new copy instead.");
		return IW_CHANGED;
	}

	for (uint32_t index = 1; index <= IW_FILE_MAX_COPIES; ++index)
	{
		const iw_arena_mark mark = iw_arena_save(&temp->arena);
		const iw_wstring backup = numbered_path(&temp->arena, temp->target_path, IW_WSTR("-original"), index);
		if (backup.p == NULL)
		{
			CloseHandle(original);
			return iw_error_from_system(&temp->error, ERROR_NOT_ENOUGH_MEMORY);
		}
		const iw_wstring backup_name = iw_path_extended(&temp->arena, backup);
		const DWORD staged = rename_handle(original, backup_name, &temp->arena);
		if (staged == ERROR_FILE_EXISTS || staged == ERROR_ALREADY_EXISTS)
		{
			iw_arena_restore(&temp->arena, mark);
			continue;
		}
		if (staged != ERROR_SUCCESS)
		{
			CloseHandle(original);
			return iw_error_from_system(&temp->error, staged);
		}

		const DWORD published = rename_handle(temp->file, target, &temp->arena);
		if (published == ERROR_SUCCESS)
		{
			CloseHandle(original);
			return IW_OK;
		}
		const DWORD restored = rename_handle(original, target, &temp->arena);
		CloseHandle(original);
		if (restored != ERROR_SUCCESS)
		{
			set_error_with_path(&temp->error, "Nothing was overwritten. The original is retained at:\n", backup);
			return IW_FAILED;
		}
		return iw_error_from_system(&temp->error, published);
	}
	CloseHandle(original);
	set_error(&temp->error, IW_EXISTS, "The file exists.");
	return IW_EXISTS;
}

static iw_status temp_open(iw_file_temp* temp, iw_wstring destination, iw_wstring prefix, bool capture_stamp,
                           bool replacing, const iw_file_stamp* expected)
{
	iw_file_temp_abort(temp);
	temp->write_error = ERROR_SUCCESS;
	temp->position = 0;
	temp->capture_stamp = capture_stamp;
	temp->replacing = replacing;
	if (expected != NULL) temp->expected = *expected;
	else memset(&temp->expected, 0, sizeof temp->expected);
	memset(&temp->committed, 0, sizeof temp->committed);
	temp->error.status = IW_OK;
	temp->error.text[0] = '\0';
	temp->stream.ctx = temp;
	temp->stream.write_at = temp_stream_write_at;
	temp->stream.resize = temp_stream_resize;
	temp->stream.flush = temp_stream_flush;
	iw_arena_init_growable(&temp->arena, 1024);

	const iw_wstring target = iw_path_absolute(&temp->arena, destination);
	if (target.p == NULL) return temp_fail(temp, error_or(ERROR_INVALID_NAME));
	const iw_wstring name = iw_path_file_name(target);
	if (name.len == 0) return temp_fail(temp, ERROR_INVALID_NAME);
	for (size_t i = 0; i < name.len; ++i)
	{
		if (name.p[i] == L':') return temp_fail(temp, ERROR_INVALID_NAME);
	}
	temp->target_path = target;
	const iw_wstring temporary = iw_path_temporary_sibling(&temp->arena, target, prefix);
	if (temporary.p == NULL) return temp_fail(temp, ERROR_GEN_FAILURE);
	temp->temp_path = temporary;

	const iw_wstring full = iw_path_extended(&temp->arena, temporary);
	const DWORD access = GENERIC_WRITE | FILE_READ_ATTRIBUTES | DELETE | (capture_stamp ? GENERIC_READ : 0);
	const HANDLE file = CreateFileW(full.p, access, FILE_SHARE_READ, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE) return temp_fail(temp, error_or(ERROR_ACCESS_DENIED));
	temp->file = file;
	temp->owns_temp = true;
	return IW_OK;
}

iw_status iw_file_temp_create(iw_file_temp* temp, iw_wstring destination, iw_wstring prefix, bool capture_stamp)
{
	return temp_open(temp, destination, prefix, capture_stamp, false, NULL);
}

iw_status iw_file_temp_create_replacing(iw_file_temp* temp, iw_wstring destination, const iw_file_stamp* expected)
{
	return temp_open(temp, destination, IW_WSTR(".iw-output-"), true, true, expected);
}

iw_status iw_file_temp_commit(iw_file_temp* temp, iw_progress progress)
{
	memset(&temp->committed, 0, sizeof temp->committed);
	if (temp->file == NULL) return temp_fail(temp, ERROR_INVALID_HANDLE);
	if (temp->write_error != ERROR_SUCCESS) return temp_fail(temp, temp->write_error);
	if (!FlushFileBuffers(temp->file)) return temp_fail(temp, error_or(ERROR_WRITE_FAULT));

	bool has_digest = false;
	uint8_t digest[32];
	if (temp->capture_stamp)
	{
		const iw_status status = file_digest(temp->file, progress, digest);
		if (status == IW_CANCELLED)
		{
			iw_file_temp_abort(temp);
			return IW_CANCELLED;
		}
		has_digest = status == IW_OK;
	}
	if (progress.cancelled != NULL && progress.cancelled(progress.ctx))
	{
		iw_file_temp_abort(temp);
		return IW_CANCELLED;
	}

	const iw_status published = temp->replacing ? commit_replacing(temp) : commit_new(temp);
	if (published != IW_OK)
	{
		iw_file_temp_abort(temp);
		return published;
	}

	temp->owns_temp = false;
	if (has_digest && stamp_of_handle(&temp->committed, temp->file, false) == IW_OK)
	{
		memcpy(temp->committed.digest, digest, sizeof digest);
		temp->committed.has_digest = true;
	}
	CloseHandle(temp->file);
	temp->file = NULL;
	iw_arena_free(&temp->arena);
	temp->temp_path.p = NULL;
	temp->temp_path.len = 0;
	temp->target_path.p = NULL;
	temp->target_path.len = 0;
	return IW_OK;
}

void iw_file_temp_abort(iw_file_temp* temp)
{
	if (temp->file != NULL)
	{
		if (temp->owns_temp)
		{
			FILE_DISPOSITION_INFO disposition;
			disposition.DeleteFile = TRUE;
			SetFileInformationByHandle(temp->file, FileDispositionInfo, &disposition, sizeof disposition);
		}
		CloseHandle(temp->file);
		temp->file = NULL;
	}
	temp->owns_temp = false;
	iw_arena_free(&temp->arena);
	temp->temp_path.p = NULL;
	temp->temp_path.len = 0;
	temp->target_path.p = NULL;
	temp->target_path.len = 0;
}

/* ---- Paths ---------------------------------------------------------------------------------------------------------- */

iw_wstring iw_path_join(iw_arena* a, iw_wstring dir, iw_wstring name)
{
	return join_path(a, dir, name);
}

iw_wstring iw_path_temporary_sibling(iw_arena* a, iw_wstring path, iw_wstring prefix)
{
	iw_wstring empty = {NULL, 0};
	GUID id;
	wchar_t text[40];
	if (FAILED(CoCreateGuid(&id)) || StringFromGUID2(&id, text, 40) == 0) return empty;
	const iw_wstring parts[3] = {prefix, iw_wstring_cstr(text), IW_WSTR(".tmp")};
	const iw_wstring name = path_concat(a, parts, 3);
	if (name.p == NULL) return empty;
	return join_path(a, iw_path_parent(path), name);
}

iw_wstring iw_path_file_name(iw_wstring path)
{
	size_t start = path.len;
	while (start > 0 && !is_separator(path.p[start - 1])) --start;
	return iw_wstring_sub(path, start, path.len - start);
}

/* std::filesystem's rules: a name with no dot, or with only a leading one, has no extension; "." and ".." have none. */
iw_wstring iw_path_extension(iw_wstring path)
{
	const iw_wstring name = iw_path_file_name(path);
	const iw_wstring none = iw_wstring_sub(name, name.len, 0);
	if (iw_wstring_eq(name, IW_WSTR(".")) || iw_wstring_eq(name, IW_WSTR(".."))) return none;
	for (size_t i = name.len; i-- > 0;)
	{
		if (name.p[i] == L'.') return i == 0 ? none : iw_wstring_sub(name, i, name.len - i);
	}
	return none;
}

iw_wstring iw_path_stem(iw_wstring path)
{
	const iw_wstring name = iw_path_file_name(path);
	const iw_wstring extension = iw_path_extension(path);
	return iw_wstring_sub(name, 0, name.len - extension.len);
}

iw_wstring iw_path_parent(iw_wstring path)
{
	size_t after = path.len;
	while (after > 0 && !is_separator(path.p[after - 1])) --after;
	if (after == 0) return iw_wstring_sub(path, 0, 0);
	size_t end = after - 1;
	if (end > 0 && path.p[end - 1] == L':') end = after;
	return iw_wstring_sub(path, 0, end);
}

iw_wstring iw_path_free_copy(iw_arena* a, iw_wstring path, iw_wstring suffix, uint32_t limit)
{
	iw_wstring empty = {NULL, 0};
	if (iw_path_file_name(path).len == 0) return empty;
	for (uint32_t index = 1; index <= limit; ++index)
	{
		const iw_arena_mark mark = iw_arena_save(a);
		const iw_wstring candidate = numbered_path(a, path, suffix, index);
		if (candidate.p == NULL) return empty;
		if (GetFileAttributesW(candidate.p) != INVALID_FILE_ATTRIBUTES)
		{
			iw_arena_restore(a, mark);
			continue;
		}
		if (GetLastError() != ERROR_FILE_NOT_FOUND) return empty;
		return candidate;
	}
	return empty;
}

bool iw_path_exists(iw_wstring path)
{
	return path.p != NULL && GetFileAttributesW(path.p) != INVALID_FILE_ATTRIBUTES;
}

iw_wstring iw_path_extended(iw_arena* a, iw_wstring path)
{
	if (path.len >= 4 && wcsncmp(path.p, L"\\\\?\\", 4) == 0) return path_copy(a, path);
	if (path.len >= 2 && path.p[0] == L'\\' && path.p[1] == L'\\')
	{
		const iw_wstring parts[2] = {IW_WSTR("\\\\?\\UNC\\"), iw_wstring_sub(path, 2, path.len - 2)};
		return path_concat(a, parts, 2);
	}
	const iw_wstring parts[2] = {IW_WSTR("\\\\?\\"), path};
	return path_concat(a, parts, 2);
}

iw_wstring iw_path_absolute(iw_arena* a, iw_wstring path)
{
	iw_wstring empty = {NULL, 0};
	if (path.p == NULL) return empty;
	const DWORD needed = GetFullPathNameW(path.p, 0, NULL, NULL);
	if (needed == 0) return empty;
	wchar_t* buffer = iw_arena_array(a, needed, sizeof(wchar_t), _Alignof(wchar_t));
	if (buffer == NULL) return empty;
	const DWORD got = GetFullPathNameW(path.p, needed, buffer, NULL);
	if (got == 0 || got >= needed) return empty;
	return iw_wstring_make(buffer, got);
}

iw_wstring iw_module_path(iw_arena* a)
{
	iw_wstring empty = {NULL, 0};
	for (size_t capacity = 512; capacity <= IW_FILE_MAX_PATH_CHARS; capacity *= 2)
	{
		wchar_t* buffer = iw_arena_array(a, capacity, sizeof(wchar_t), _Alignof(wchar_t));
		if (buffer == NULL) return empty;
		const DWORD got = GetModuleFileNameW(NULL, buffer, (DWORD)capacity);
		if (got == 0) return empty;
		if (got < capacity - 1) return iw_wstring_make(buffer, got);
	}
	return empty;
}

iw_wstring iw_module_dir(iw_arena* a)
{
	const iw_wstring module = iw_module_path(a);
	return path_copy(a, iw_path_parent(module));
}

iw_wstring iw_module_stem(iw_arena* a)
{
	const iw_wstring module = iw_module_path(a);
	return path_copy(a, iw_path_stem(module));
}
