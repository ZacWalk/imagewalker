/* ImageWalker 2.0, 2.2 and 2.3 in C: the system services of the application, and the status every call returns.

   The files these functions write keep their names, places and layouts exactly as the legacy releases wrote them:
   <exe>.ini and <exe>.log beside the executable, crash reports beside it or in %TEMP%, the help file in %TEMP%, and the
   screenshot wherever --screenshot names it. Implementations are in iw_sys_log.c, iw_sys_ini.c, iw_sys_args.c,
   iw_sys_help.c, iw_sys_crash.c and iw_screenshot.c.

   Everything here runs on the UI thread, except the log, which any thread may write to, and the crash reporter, which
   runs on a thread of its own after a fault. */

#ifndef IW_SYS_H
#define IW_SYS_H

#include "iw_base.h"
#include "iw_text.h"

#include <stdbool.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- Status and error ------------------------------------------------------------------------------------------- */

/* Why an application operation failed. IW_OK is zero, so a status tests as a boolean. The codec and file layers map
   libfiles' dd_status onto these, and keep libfiles' words in iw_error.text. */
typedef enum iw_status
{
	IW_OK = 0,
	IW_CANCELLED,      /* the user, a newer request or the exit stopped the work: never an error message */
	IW_FAILED,         /* a system call or a rule failed; iw_error says why */
	IW_UNSUPPORTED,    /* the format, operation or option is not one this build supports */
	IW_MALFORMED,      /* the input breaks its format */
	IW_TRUNCATED,      /* the input ends early */
	IW_RESOURCE_LIMIT, /* more memory or pixels than the budget allows */
	IW_CHANGED,        /* the file changed since it was read or approved: nothing is written */
	IW_EXISTS,         /* the destination exists and must not be replaced */
	IW_ACCESS_DENIED   /* the file or folder cannot be read or written */
} iw_status;

/* The text for a failure, in UTF-8 as libfiles writes it. */
typedef struct iw_error
{
	iw_status status;
	char text[256];
} iw_error;

/* The status as a short lower-case phrase, as the log names it: "failed", "access denied". */
const char* iw_status_name(iw_status status);
/* Records a Win32 error code in error: its system text, trimmed and in UTF-8, or "Error <n>" when the system has none.
   Returns IW_ACCESS_DENIED for ERROR_ACCESS_DENIED and IW_FAILED otherwise. */
iw_status iw_error_from_system(iw_error* error, DWORD code);

/* ---- Log: <exe stem>.log, truncated at each start ----------------------------------------------------------------- */

#define IW_LOG_LINE_CHARS                                                                                              \
	2047 /* the longest text one line holds, in UTF-16 units (logfile.h's 2048-character buffer) */

/* The log's state, a member of app. The buffers are used under the lock, so no line allocates. The crash reporter never
   takes the lock (iw_sys_crash.c). */
typedef struct iw_log_state
{
	HANDLE file;           /* null while the log is closed, or when no name was free */
	CRITICAL_SECTION lock; /* serialises writers */
	bool lock_ready;
	uint32_t warnings;
	uint32_t errors;
	DWORD started_ticks;
	wchar_t text[IW_LOG_LINE_CHARS + 1]; /* a message, formatted and cut to the line's text limit */
	wchar_t line[IW_LOG_LINE_CHARS + 1]; /* a whole line before it is converted */
	wchar_t message[512];                /* a system error's text, for iw_log_last_error */
	uint8_t bytes[6144];                 /* the line as UTF-8: three bytes at most a UTF-16 unit */
} iw_log_state;

/* Prepares the lock of a log that is not opened: it still counts warnings and errors, and writes nothing. */
void iw_log_init(iw_log_state* log);
/* Opens <module_dir>\<exe_stem>.log with CREATE_ALWAYS and writes the banner: "<release name> starting -- <module
   path>", "settings: <ini path>" and "command line: <command line>". When another live copy holds the name,
   <exe_stem>-<pid>.log is used instead. */
void iw_log_open(iw_log_state* log, iw_wstring module_dir, iw_wstring exe_stem);
void iw_log_info(iw_log_state* log, iw_wstring text);
void iw_log_warn(iw_log_state* log, iw_wstring text);
void iw_log_error(iw_log_state* log, iw_wstring text);
/* An error line "<what> failed: <code> <system text>" for the calling thread's last Win32 error. */
void iw_log_last_error(iw_log_state* log, iw_wstring what);
/* The closing lines: "exit code N", "uptime N ms, W warnings, E errors", "exiting". The file is then closed. */
void iw_log_close(iw_log_state* log, int exit_code);

/* ---- Settings file: <exe stem>.ini beside the executable, UTF-16 with a byte order mark -------------------------------- */

/* A key's value as the Win32 profile API reads it: sections nest with a backslash ("Settings\Defaults"). Integers take
   the digits at the start of the text, as _tcstol does, so junk reads as 0 once a value exists; a bool is true when the
   number is not zero. An absent or empty value gives the fallback. Binary values are lowercase hex, two digits a byte,
   and iw_ini_read_binary succeeds only when the stored length is exactly out.len. */
bool iw_ini_has_key(iw_wstring path, iw_wstring section, iw_wstring key);
int32_t iw_ini_read_int(iw_wstring path, iw_wstring section, iw_wstring key, int32_t fallback);
uint32_t iw_ini_read_dword(iw_wstring path, iw_wstring section, iw_wstring key, uint32_t fallback);
bool iw_ini_read_bool(iw_wstring path, iw_wstring section, iw_wstring key, bool fallback);
/* The text of the key, copied into a. False, with text unchanged, when the key is absent; true for an empty value. */
bool iw_ini_read_text(iw_arena* a, iw_wstring path, iw_wstring section, iw_wstring key, iw_wstring* text);
/* The text of the key copied into a, or the fallback when the key is absent or empty. */
iw_wstring iw_ini_read_string(iw_arena* a, iw_wstring path, iw_wstring section, iw_wstring key, iw_wstring fallback);
bool iw_ini_read_binary(iw_wstring path, iw_wstring section, iw_wstring key, iw_slice_u8 out);

/* The first write creates the file with its byte order mark, so every later write is UTF-16. Writes are unchecked, as the
   legacy's were: a file that cannot be written keeps its old values. */
void iw_ini_write_int(iw_wstring path, iw_wstring section, iw_wstring key, int32_t value);
void iw_ini_write_dword(iw_wstring path, iw_wstring section, iw_wstring key, uint32_t value);
void iw_ini_write_bool(iw_wstring path, iw_wstring section, iw_wstring key, bool value);
void iw_ini_write_string(iw_wstring path, iw_wstring section, iw_wstring key, iw_wstring value);
void iw_ini_write_binary(iw_wstring path, iw_wstring section, iw_wstring key, iw_view_u8 value);
void iw_ini_delete_section(iw_wstring path, iw_wstring section);
/* A child section below a parent: "Settings" and "Defaults" give "Settings\Defaults". An empty part gives the other one.
   Copied into a. */
iw_wstring iw_ini_section_join(iw_arena* a, iw_wstring parent, iw_wstring child);

/* ---- Command line ----------------------------------------------------------------------------------------------- */

/* The leading integer of text, as _tcstol and _tcstoul read it in base 10: white space, an optional sign, then digits.
   Junk reads as 0. The first clamps to the 32-bit long's range; the second wraps a minus sign and clamps to the unsigned
   long's range. */
int32_t iw_parse_long(iw_wstring text);
uint32_t iw_parse_ulong(iw_wstring text);

typedef enum iw_run_mode
{
	IW_RUN_NORMAL,
	IW_RUN_TEST,       /* /test, or -test: the in-app suites, run without the log and the crash handler */
	IW_RUN_SCREENSHOT, /* --screenshot <new PNG file> [existing folder or image] */
	IW_RUN_USAGE       /* a malformed --screenshot: the usage line goes to stderr and the exit code is 2 */
} iw_run_mode;

typedef struct iw_args
{
	iw_run_mode mode;
	iw_wstring path;       /* the folder or photo to open first, or empty */
	iw_wstring screenshot; /* the absolute PNG path, for IW_RUN_SCREENSHOT */
} iw_args;

/* Reads the start-up's arguments: command_line is the text after the program's name (WinMain's lpCmdLine), and the
   --screenshot arguments come from GetCommandLineW as the legacy releases read them. Strings are copied into a. */
iw_args iw_args_parse(iw_arena* a, iw_wstring command_line);
/* The same rules over given arguments: argv[0] is the program's name, and command_line is the text after it. Tests use
   this to check the argument table without a process of their own. */
iw_args iw_args_parse_argv(iw_arena* a, iw_wstring command_line, int argc, const wchar_t* const* argv);
/* Writes the usage line of a malformed --screenshot to stderr. The start-up then ends with exit code 2. */
void iw_args_report_usage(void);

/* ---- Help ------------------------------------------------------------------------------------------------------ */

/* The help context IDs the program opens, as helpids.h defines them. */
#define IW_HELP_CONTACT_SUPPORT 131086

/* "ImageWalker-<16 lowercase hex digits>.chm": the name of the copy of these help bytes, the digits being FNV-1a 64 of
   the bytes. Copied into a. */
iw_wstring iw_help_file_name(iw_arena* a, iw_view_u8 bytes);
/* Writes the help the executable embeds in folder, unless an identical copy without a web mark is there already.
   Returns the copy's path in a, or empty when no copy can be written. */
iw_wstring iw_help_prepare_in(iw_wstring folder, iw_arena* a);
/* Opens the embedded help at a context ID (0: the default topic), with the two warnings the legacy showed. */
void iw_help_open(HWND owner, uint32_t context_id);

/* ---- Crash reporting -------------------------------------------------------------------------------------------- */

/* The crash reporter's state, a member of app. Its files are <app>-crash-YYYYMMDD-HHMMSS-<pid>.log and .dmp, written
   beside the executable when it is writable, else in %TEMP%. The report is built in the static buffers below, so the
   fault path allocates nothing of its own. */
typedef struct iw_crash_state
{
	wchar_t app_name[64]; /* the crash name from the release: the file names, the message box caption */
	wchar_t exe_path[4096];
	wchar_t report_dir[4096];
	char version[64];   /* the executable's file version, or empty */
	HANDLE report_file; /* the report being written, or invalid */
	HANDLE request_event;
	HANDLE done_event;
	HANDLE report_thread;
	DWORD report_thread_id;
	volatile LONG reporting; /* one report per process: set by the first fault */
	bool symbols;            /* the symbol handler is initialised */
	bool trace;              /* IW_TRACE=1 */
	bool trace_throw;        /* IW_TRACE_THROW=1 */
	bool installed;
	struct
	{
		wchar_t reason[1024];
		wchar_t log_path[4096];
		EXCEPTION_POINTERS* pointers;
		CONTEXT context;
		HANDLE thread;
		DWORD thread_id;
	} pending;
	char line[4096];                    /* one line of the report, formatted before it is written */
	wchar_t message[1024 + 4096 + 256]; /* the message box's text */
} iw_crash_state;

/* Installs the handlers, once, after the command line is read and before the log opens: unhandled exceptions, faults in
   window procedures, invalid C runtime parameters, abort() and broken invariants (iw_trap). */
void iw_crash_install(iw_crash_state* crash, iw_wstring app_name);

/* ---- Screenshot (--screenshot) ----------------------------------------------------------------------------------- */

/* Writes "ImageWalker screenshot: <text>" and, when given, " <path>" to stderr and to the debugger, as a line. */
void iw_screenshot_report(iw_wstring text, iw_wstring path);
/* Arms a screenshot run once the main window exists. Ten seconds later the window is captured with PrintWindow, a new PNG
   is published at png_path and the window is closed. Returns false, after reporting it, when the timer cannot be set;
   the frame then destroys its window. */
bool iw_screenshot_arm(HWND main_window, iw_wstring png_path);
/* The process's exit code for the run that ended with code: code itself, unless this is a screenshot run that closed
   without saving the PNG, which gives 1 (with a report). The frame calls it with 0 as it posts the quit message. */
int iw_screenshot_result(int code);

#ifdef __cplusplus
}
#endif

#endif
