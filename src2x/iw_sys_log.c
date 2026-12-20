/* ImageWalker 2.0, 2.2 and 2.3 in C: the log, <exe stem>.log, and the names of statuses and Windows errors.

   The log is a plain text run log written beside the executable. It is truncated at each start, so it describes the
   most recent run, and every line is UTF-8 with a CRLF and no byte order mark. The lines, their level column and their
   length limits are the legacy's (logfile.h): a text is cut at 2047 characters, and a line is cut at the same length.

   Nothing here allocates per line: the buffers are members of the log's state, used under its lock. */

#include "iw_sys.h"
#include "iw_file.h"
#include "iw_release.h"

#include <inttypes.h>
#include <string.h>
#include <wchar.h>

/* The banner of logfile.h is formatted into a 1024-character buffer, so each banner line is cut to 1023 characters. */
#define IW_LOG_BANNER_CHARS 1023
#define IW_ERROR_TEXT_BYTES 255

const char* iw_status_name(iw_status status)
{
	switch (status)
	{
	case IW_OK: return "ok";
	case IW_CANCELLED: return "cancelled";
	case IW_FAILED: return "failed";
	case IW_UNSUPPORTED: return "unsupported";
	case IW_MALFORMED: return "malformed";
	case IW_TRUNCATED: return "truncated";
	case IW_RESOURCE_LIMIT: return "resource limit";
	case IW_CHANGED: return "changed";
	case IW_EXISTS: return "exists";
	case IW_ACCESS_DENIED: return "access denied";
	}
	return "unknown";
}

/* The system's words for a code, into out and NUL terminated: the count of characters, zero when there are none. The
   system's text ends in a CRLF, which the caller keeps or trims. */
static DWORD iw_system_text(wchar_t* out, DWORD capacity, DWORD code)
{
	const DWORD length = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, code, 0, out,
	                                    capacity, NULL);
	if (length == 0 || length >= capacity)
	{
		out[0] = 0;
		return 0;
	}
	return length;
}

/* The text as UTF-8 in error->text: as much of it as fits, cut at a whole character. */
static void iw_error_store(iw_error* error, iw_wstring text)
{
	size_t take = text.len;
	int bytes = 0;
	while (take != 0)
	{
		bytes = WideCharToMultiByte(CP_UTF8, 0, text.p, (int)take, error->text, IW_ERROR_TEXT_BYTES, NULL, NULL);
		if (bytes > 0) break;
		--take;
	}
	error->text[bytes > 0 ? bytes : 0] = 0;
}

iw_status iw_error_from_system(iw_error* error, DWORD code)
{
	wchar_t message[512];
	DWORD length = iw_system_text(message, 512, code);
	/* The error keeps the system's words on one line, trimmed, as the legacy's FormatOsError did. */
	for (DWORD i = 0; i < length; ++i)
		if (message[i] == L'\r' || message[i] == L'\n') message[i] = L' ';
	DWORD begin = 0;
	while (begin < length && message[begin] == L' ') ++begin;
	while (length > begin && message[length - 1] == L' ') --length;

	error->status = code == ERROR_ACCESS_DENIED ? IW_ACCESS_DENIED : IW_FAILED;
	if (length > begin)
	{
		iw_error_store(error, iw_wstring_make(message + begin, length - begin));
	}
	else
	{
		wchar_t fallback[32];
		const int n = swprintf_s(fallback, 32, L"Error %" PRIu32, (uint32_t)code);
		iw_error_store(error, iw_wstring_make(fallback, n > 0 ? (size_t)n : 0));
	}
	return error->status;
}

/* ---- The log ------------------------------------------------------------------------------------------------------------- */

void iw_log_init(iw_log_state* log)
{
	if (log->lock_ready) return;
	InitializeCriticalSection(&log->lock);
	log->lock_ready = true;
}

/* Writes one line of level and text, which is already cut to the text limit. The caller holds the lock. */
static void iw_log_emit(iw_log_state* log, const wchar_t* level, const wchar_t* text)
{
	if (log->file == NULL) return;

	SYSTEMTIME now;
	GetLocalTime(&now);
	int length = _snwprintf_s(log->line, IW_LOG_LINE_CHARS + 1, _TRUNCATE, L"%02u:%02u:%02u.%03u %-5ls %ls\r\n",
	                          now.wHour, now.wMinute, now.wSecond, now.wMilliseconds, level, text);
	/* _TRUNCATE reports -1 when it clipped, but the buffer is still terminated. */
	if (length < 0) length = (int)wcslen(log->line);
	if (length <= 0) return;

	const int bytes = WideCharToMultiByte(CP_UTF8, 0, log->line, length, (char*)log->bytes, (int)sizeof log->bytes,
	                                      NULL, NULL);
	if (bytes <= 0) return;
	DWORD written = 0;
	WriteFile(log->file, log->bytes, (DWORD)bytes, &written, NULL);
}

/* The text cut to the text limit, then one line of the level. */
static void iw_log_write(iw_log_state* log, const wchar_t* level, iw_wstring text)
{
	iw_log_init(log);
	const size_t take = text.len > IW_LOG_LINE_CHARS ? IW_LOG_LINE_CHARS : text.len;
	EnterCriticalSection(&log->lock);
	if (take != 0) memcpy(log->text, text.p, take * sizeof(wchar_t));
	log->text[take] = 0;
	iw_log_emit(log, level, log->text);
	LeaveCriticalSection(&log->lock);
}

void iw_log_info(iw_log_state* log, iw_wstring text)
{
	iw_log_write(log, L"info", text);
}

void iw_log_warn(iw_log_state* log, iw_wstring text)
{
	iw_log_init(log);
	EnterCriticalSection(&log->lock);
	++log->warnings;
	LeaveCriticalSection(&log->lock);
	iw_log_write(log, L"warn", text);
}

void iw_log_error(iw_log_state* log, iw_wstring text)
{
	iw_log_init(log);
	EnterCriticalSection(&log->lock);
	++log->errors;
	LeaveCriticalSection(&log->lock);
	iw_log_write(log, L"error", text);
}

void iw_log_last_error(iw_log_state* log, iw_wstring what)
{
	const DWORD code = GetLastError();
	iw_log_init(log);
	EnterCriticalSection(&log->lock);
	++log->errors;
	if (iw_system_text(log->message, sizeof log->message / sizeof log->message[0], code) == 0) log->message[0] = 0;
	const size_t take = what.len > 512 ? 512 : what.len;
	wchar_t name[513];
	if (take != 0) memcpy(name, what.p, take * sizeof(wchar_t));
	name[take] = 0;
	_snwprintf_s(log->text, IW_LOG_LINE_CHARS + 1, _TRUNCATE, L"%ls failed: %" PRIu32 L" %ls", name, (uint32_t)code,
	             log->message);
	iw_log_emit(log, L"error", log->text);
	LeaveCriticalSection(&log->lock);
}

/* dir, a backslash, stem and tail, NUL terminated in a: the name of the log or the settings file beside the executable. */
static iw_wstring iw_log_file_name(iw_arena* a, iw_wstring dir, iw_wstring stem, iw_wstring tail)
{
	iw_wstring empty = {NULL, 0};
	const bool separator = dir.len != 0;
	size_t total;
	if (!iw_add_size(dir.len + (separator ? 1 : 0), stem.len, &total) || !iw_add_size(total, tail.len, &total))
		return empty;
	wchar_t* p = (wchar_t*)iw_arena_alloc_uninit(a, (total + 1) * sizeof(wchar_t), sizeof(wchar_t));
	if (p == NULL) return empty;
	size_t at = 0;
	if (dir.len != 0)
	{
		memcpy(p, dir.p, dir.len * sizeof(wchar_t));
		at = dir.len;
		p[at++] = L'\\';
	}
	memcpy(p + at, stem.p, stem.len * sizeof(wchar_t));
	memcpy(p + at + stem.len, tail.p, tail.len * sizeof(wchar_t));
	p[total] = 0;
	return iw_wstring_make(p, total);
}

void iw_log_open(iw_log_state* log, iw_wstring module_dir, iw_wstring exe_stem)
{
	iw_log_init(log);
	EnterCriticalSection(&log->lock);
	if (log->file != NULL)
	{
		LeaveCriticalSection(&log->lock);
		return;
	}

	iw_arena scratch;
	iw_arena_init_growable(&scratch, 0);
	const iw_wstring path = iw_log_file_name(&scratch, module_dir, exe_stem, IW_WSTR(".log"));
	const iw_wstring ini = iw_log_file_name(&scratch, module_dir, exe_stem, IW_WSTR(".ini"));

	/* CREATE_ALWAYS truncates, so a second writer would interleave: a second copy gets its own process-named log. */
	const DWORD share = FILE_SHARE_READ | FILE_SHARE_DELETE;
	log->file = CreateFileW(path.p, GENERIC_WRITE, share, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (log->file == INVALID_HANDLE_VALUE)
	{
		wchar_t suffix[48];
		const int n = swprintf_s(suffix, 48, L"-%" PRIu32 L".log", (uint32_t)GetCurrentProcessId());
		const iw_wstring alternate = iw_log_file_name(&scratch, module_dir, exe_stem,
		                                              iw_wstring_make(suffix, n > 0 ? (size_t)n : 0));
		log->file = CreateFileW(alternate.p, GENERIC_WRITE, share, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	}
	if (log->file == INVALID_HANDLE_VALUE) log->file = NULL;

	if (log->file != NULL)
	{
		log->started_ticks = GetTickCount();
		wchar_t banner[IW_LOG_BANNER_CHARS + 1];
		const iw_wstring name = iw_release_get()->name;
		const iw_wstring module = iw_module_path(&scratch);
		_snwprintf_s(banner, IW_LOG_BANNER_CHARS + 1, _TRUNCATE, L"%.*ls starting -- %.*ls", (int)name.len, name.p,
		             (int)module.len, module.p);
		iw_log_emit(log, L"info", banner);
		_snwprintf_s(banner, IW_LOG_BANNER_CHARS + 1, _TRUNCATE, L"settings: %.*ls", (int)ini.len, ini.p);
		iw_log_emit(log, L"info", banner);
		_snwprintf_s(banner, IW_LOG_BANNER_CHARS + 1, _TRUNCATE, L"command line: %ls", GetCommandLineW());
		iw_log_emit(log, L"info", banner);
	}
	iw_arena_free(&scratch);
	LeaveCriticalSection(&log->lock);
}

void iw_log_close(iw_log_state* log, int exit_code)
{
	iw_log_init(log);
	EnterCriticalSection(&log->lock);
	if (log->file != NULL)
	{
		wchar_t line[IW_LOG_BANNER_CHARS + 1];
		_snwprintf_s(line, IW_LOG_BANNER_CHARS + 1, _TRUNCATE, L"exit code %d", exit_code);
		iw_log_emit(log, L"info", line);
		_snwprintf_s(line, IW_LOG_BANNER_CHARS + 1, _TRUNCATE,
		             L"uptime %" PRIu32 L" ms, %" PRIu32 L" warnings, %" PRIu32 L" errors",
		             (uint32_t)(GetTickCount() - log->started_ticks), log->warnings, log->errors);
		iw_log_emit(log, L"info", line);
		iw_log_emit(log, L"info", L"exiting");
		CloseHandle(log->file);
		log->file = NULL;
	}
	LeaveCriticalSection(&log->lock);
}
