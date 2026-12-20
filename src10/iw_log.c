#include "iw_app.h"

#include <inttypes.h>
#include <stdio.h>
#include <strsafe.h>

#define IW_LOG_LINE 2048    /* a line with its terminator: the old run log's line buffer */
#define IW_LOG_BANNER 1024  /* a banner or counter line */
#define IW_LOG_MESSAGE 2048 /* a system message for iw_log_last_error */
#define IW_LOG_ARENA_CHUNK 4096

typedef struct iw_log_entry iw_log_entry;
struct iw_log_entry
{
	iw_log_entry* next; /* the next name in ascending order */
	iw_string name;
	int64_t value;
};

static CRITICAL_SECTION iw_log_mutex;
static INIT_ONCE iw_log_once = INIT_ONCE_STATIC_INIT;
static iw_arena iw_log_arena;
static iw_log_entry* iw_log_entries;
static HANDLE iw_log_file = INVALID_HANDLE_VALUE;
static DWORD iw_log_start_tick;
static int32_t iw_log_warnings;
static int32_t iw_log_errors;
static wchar_t iw_log_sibling[IW_PATH_CAP];

static BOOL CALLBACK iw_log_init_once(PINIT_ONCE once, PVOID parameter, PVOID* context)
{
	(void)once;
	(void)parameter;
	(void)context;
	InitializeCriticalSection(&iw_log_mutex);
	iw_arena_init_growable(&iw_log_arena, IW_LOG_ARENA_CHUNK);
	return TRUE;
}

static void iw_log_lock(void)
{
	InitOnceExecuteOnce(&iw_log_once, iw_log_init_once, NULL, NULL);
	EnterCriticalSection(&iw_log_mutex);
}

static void iw_log_unlock(void)
{
	LeaveCriticalSection(&iw_log_mutex);
}

/* Appends text to line; what does not fit is cut before a character that would be split. */
static void iw_log_add(iw_string_buf* line, iw_string text)
{
	const size_t room = line->cap - line->len;
	if (text.len > room)
	{
		size_t take = room;
		while (take > 0 && (text.p[take] & 0xC0) == 0x80) --take;
		text = iw_string_sub(text, 0, take);
	}
	iw_string_buf_add(line, text);
}

static iw_string iw_log_level_text(iw_log_level level)
{
	switch (level)
	{
	case IW_LOG_WARN: return IW_STR("warn ");
	case IW_LOG_ERROR: return IW_STR("error");
	default: return IW_STR("info ");
	}
}

/* Writes one timestamped line to the open log. The caller holds the lock. */
static void iw_log_emit(iw_string level, iw_string text)
{
	uint8_t bytes[IW_LOG_LINE];
	iw_string_buf line;
	char stamp[32];
	SYSTEMTIME now;
	DWORD written = 0;
	if (iw_log_file == INVALID_HANDLE_VALUE) return;
	GetLocalTime(&now);
	snprintf(stamp, sizeof stamp, "%02" PRIu32 ":%02" PRIu32 ":%02" PRIu32 ".%03" PRIu32 " ", (uint32_t)now.wHour,
	         (uint32_t)now.wMinute, (uint32_t)now.wSecond, (uint32_t)now.wMilliseconds);
	line = iw_string_buf_make(iw_slice_u8_make(bytes, sizeof bytes));
	iw_log_add(&line, iw_string_cstr(stamp));
	iw_log_add(&line, level);
	iw_log_add(&line, IW_STR(" "));
	iw_log_add(&line, text);
	iw_log_add(&line, IW_STR("\r\n"));
	WriteFile(iw_log_file, line.p, (DWORD)line.len, &written, NULL);
}

/* A banner line: its three parts, cut to the banner's length. The caller holds the lock. */
static void iw_log_banner(iw_string first, iw_string second, iw_string third)
{
	uint8_t bytes[IW_LOG_BANNER];
	iw_string_buf text = iw_string_buf_make(iw_slice_u8_make(bytes, sizeof bytes));
	iw_log_add(&text, first);
	iw_log_add(&text, second);
	iw_log_add(&text, third);
	iw_log_emit(IW_STR("info "), iw_string_buf_text(&text));
}

void iw_paths_init(void)
{
	iw_paths* paths = &iw_app.paths;
	const wchar_t* name;
	size_t dir_len = 0;
	size_t name_len;
	size_t stem_len;
	const DWORD length = GetModuleFileNameW(NULL, paths->module, IW_PATH_CAP);
	if (length == 0 || length >= IW_PATH_CAP) paths->module[0] = L'\0';
	for (size_t i = 0; paths->module[i] != L'\0'; ++i)
	{
		if (paths->module[i] == L'\\' || paths->module[i] == L'/') dir_len = i + 1;
	}
	memcpy(paths->dir, paths->module, dir_len * sizeof(wchar_t));
	paths->dir[dir_len] = L'\0';
	name = paths->module + dir_len;
	name_len = wcslen(name);
	stem_len = name_len;
	for (size_t i = 0; i < name_len; ++i)
	{
		if (name[i] == L'.') stem_len = i;
	}
	memcpy(paths->stem, name, stem_len * sizeof(wchar_t));
	paths->stem[stem_len] = L'\0';
	StringCchCopyW(paths->ini, IW_PATH_CAP, paths->dir);
	StringCchCatW(paths->ini, IW_PATH_CAP, paths->stem);
	StringCchCatW(paths->ini, IW_PATH_CAP, L".ini");
	StringCchCopyW(paths->log, IW_PATH_CAP, paths->dir);
	StringCchCatW(paths->log, IW_PATH_CAP, paths->stem);
	StringCchCatW(paths->log, IW_PATH_CAP, L".log");
}

void iw_log_open(iw_string app_name)
{
	const DWORD share = FILE_SHARE_READ | FILE_SHARE_DELETE;
	HANDLE file;
	iw_text_buf text;
	const wchar_t* command_line = GetCommandLineW();

	iw_log_lock();
	if (iw_log_file != INVALID_HANDLE_VALUE)
	{
		iw_log_unlock();
		return;
	}
	file = CreateFileW(iw_app.paths.log, GENERIC_WRITE, share, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE)
	{
		StringCchPrintfW(iw_log_sibling, IW_PATH_CAP, L"%s%s-%lu.log", iw_app.paths.dir, iw_app.paths.stem,
		                 GetCurrentProcessId());
		file = CreateFileW(iw_log_sibling, GENERIC_WRITE, share, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	}
	if (file == INVALID_HANDLE_VALUE)
	{
		iw_log_unlock();
		return;
	}
	iw_log_file = file;
	iw_log_start_tick = GetTickCount();

	iw_text_set_wide(&text, iw_app.paths.module, wcslen(iw_app.paths.module));
	iw_log_banner(app_name, IW_STR(" starting -- "), iw_text_view(&text));
	iw_text_set_wide(&text, iw_app.paths.ini, wcslen(iw_app.paths.ini));
	iw_log_banner(IW_STR("settings: "), iw_text_view(&text), IW_STR(""));
	iw_text_set_wide(&text, command_line, wcslen(command_line));
	iw_log_banner(IW_STR("command line: "), iw_text_view(&text), IW_STR(""));
	iw_log_unlock();
}

void iw_log_write(iw_log_level level, iw_string text)
{
	iw_log_lock();
	if (level == IW_LOG_WARN) ++iw_log_warnings;
	else if (level == IW_LOG_ERROR) ++iw_log_errors;
	iw_log_emit(iw_log_level_text(level), text);
	iw_log_unlock();
}

int32_t iw_log_error_count(void)
{
	int32_t count;
	iw_log_lock();
	count = iw_log_errors;
	iw_log_unlock();
	return count;
}

void iw_log_last_error(iw_string what)
{
	const DWORD code = GetLastError();
	wchar_t message[IW_LOG_MESSAGE];
	const DWORD length = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, code, 0,
	                                    message, (DWORD)ARRAYSIZE(message), NULL);
	iw_text_buf text;
	uint8_t bytes[IW_LOG_LINE];
	iw_string_buf line = iw_string_buf_make(iw_slice_u8_make(bytes, sizeof bytes));
	char number[32];
	iw_text_set_wide(&text, message, length);
	snprintf(number, sizeof number, "%" PRIu32, (uint32_t)code);
	iw_log_add(&line, what);
	iw_log_add(&line, IW_STR(" failed: "));
	iw_log_add(&line, iw_string_cstr(number));
	iw_log_add(&line, IW_STR(" "));
	iw_log_add(&line, iw_text_view(&text));
	iw_log_write(IW_LOG_ERROR, iw_string_buf_text(&line));
}

/* The order of two counter names: byte by byte, shorter first, as std::map orders the old names. */
static int iw_log_name_compare(iw_string a, iw_string b)
{
	const size_t common = a.len < b.len ? a.len : b.len;
	const int order = common != 0 ? memcmp(a.p, b.p, common) : 0;
	if (order != 0) return order;
	return a.len < b.len ? -1 : (a.len > b.len ? 1 : 0);
}

/* The counter called name, made in place when it is new; null when the arena refuses it. */
static iw_log_entry* iw_log_entry_for(iw_string name)
{
	iw_log_entry** link = &iw_log_entries;
	iw_log_entry* node;
	while (*link != NULL && iw_log_name_compare((*link)->name, name) < 0) link = &(*link)->next;
	if (*link != NULL && iw_string_eq((*link)->name, name)) return *link;
	node = (iw_log_entry*)iw_arena_alloc(&iw_log_arena, sizeof *node, _Alignof(iw_log_entry));
	if (node == NULL) return NULL;
	node->name = iw_arena_string(&iw_log_arena, name);
	if (node->name.p == NULL) return NULL;
	node->next = *link;
	*link = node;
	return node;
}

void iw_log_counter(iw_string name, int64_t delta)
{
	iw_log_entry* node;
	iw_log_lock();
	node = iw_log_entry_for(name);
	if (node != NULL) node->value += delta;
	iw_log_unlock();
}

void iw_log_close(void)
{
	iw_log_lock();
	if (iw_log_file != INVALID_HANDLE_VALUE)
	{
		char number[32];
		char uptime[256];
		for (const iw_log_entry* node = iw_log_entries; node != NULL; node = node->next)
		{
			uint8_t bytes[IW_LOG_BANNER];
			iw_string_buf line = iw_string_buf_make(iw_slice_u8_make(bytes, sizeof bytes));
			size_t pad;
			snprintf(number, sizeof number, "%" PRId64, node->value);
			iw_log_add(&line, IW_STR("counter "));
			iw_log_add(&line, node->name);
			for (pad = node->name.len; pad < 32; ++pad) iw_log_add(&line, IW_STR(" "));
			iw_log_add(&line, IW_STR(" "));
			iw_log_add(&line, iw_string_cstr(number));
			iw_log_emit(IW_STR("info "), iw_string_buf_text(&line));
		}
		snprintf(uptime, sizeof uptime, "uptime %" PRIu32 " ms, %" PRId32 " warnings, %" PRId32 " errors",
		         (uint32_t)(GetTickCount() - iw_log_start_tick), iw_log_warnings, iw_log_errors);
		iw_log_emit(IW_STR("info "), iw_string_cstr(uptime));
		iw_log_emit(IW_STR("info "), IW_STR("exiting"));
		CloseHandle(iw_log_file);
		iw_log_file = INVALID_HANDLE_VALUE;
	}
	iw_log_unlock();
}
