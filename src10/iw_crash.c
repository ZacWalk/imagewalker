#include "iw_app.h"

#include <dbghelp.h>
#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strsafe.h>
#include <winver.h>

/* The reporter's buffers. A report is written while the process is broken, so they are fixed and sized as the old
   reporter's were. */
#define IW_CRASH_PATH 4096
#define IW_CRASH_LINE 1024
#define IW_CRASH_TRACE 2048
#define IW_CRASH_FRAMES 96
#define IW_CRASH_STACK (512 * 1024) /* the report thread's stack */
#define IW_CRASH_WAIT 60000         /* ms a faulting thread waits for the report */
#define IW_CRASH_PARK 90000         /* ms a second fault parks when the report cannot finish */

typedef BOOL(WINAPI* iw_crash_policy_fn)(DWORD);

typedef struct iw_crash_pending
{
	wchar_t reason[1024];
	EXCEPTION_POINTERS* pointers;
	CONTEXT context;
	HANDLE thread;
	DWORD thread_id;
	wchar_t log_path[IW_CRASH_PATH];
} iw_crash_pending;

static wchar_t crash_app_name[64] = L"imagewalker";
static wchar_t crash_exe_path[IW_CRASH_PATH];
static wchar_t crash_report_dir[IW_CRASH_PATH];
static wchar_t crash_trace_path[IW_CRASH_PATH];
static wchar_t crash_dump_path[IW_CRASH_PATH];
static char crash_version[64];
static volatile LONG crash_reporting;
static bool crash_trace;
static bool crash_trace_throw;
static bool crash_symbols_ready;
static HANDLE crash_log = INVALID_HANDLE_VALUE;
static HANDLE crash_request_event;
static HANDLE crash_done_event;
static HANDLE crash_report_thread;
static DWORD crash_report_thread_id;
static iw_crash_pending crash_pending;

/* The wide text as UTF-8 in text; the returned pointer is text's own, NUL-terminated. */
static const char* iw_crash_utf8(iw_text_buf* text, const wchar_t* wide)
{
	if (wide == NULL) iw_text_clear(text);
	else iw_text_set_wide(text, wide, wcslen(wide));
	return text->text;
}

/* Writes one line of the report to the log, as raw bytes, and to the debugger. */
static void iw_crash_out(const char* line)
{
	const size_t length = strlen(line);
	wchar_t wide[IW_CRASH_LINE];
	DWORD written = 0;
	if (length == 0) return;
	if (iw_text_wide_into(iw_string_make((const uint8_t*)line, length), wide, ARRAYSIZE(wide)) != 0)
		OutputDebugStringW(wide);
	if (crash_log != INVALID_HANDLE_VALUE) WriteFile(crash_log, line, (DWORD)length, &written, NULL);
}

/* Appends a line to the trace log when IW_TRACE is set, and to the debugger. */
static void iw_crash_trace_line(const char* text)
{
	uint8_t bytes[IW_CRASH_TRACE];
	wchar_t wide[IW_CRASH_TRACE];
	size_t length = strlen(text);
	size_t total;
	HANDLE file;
	DWORD written = 0;
	if (!crash_trace) return;
	if (length > IW_CRASH_TRACE - 2) length = IW_CRASH_TRACE - 2;
	memcpy(bytes, text, length);
	bytes[length] = '\r';
	bytes[length + 1] = '\n';
	total = length + 2;
	if (iw_text_wide_into(iw_string_make(bytes, total), wide, ARRAYSIZE(wide)) != 0) OutputDebugStringW(wide);
	file = CreateFileW(crash_trace_path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
	                   OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE) return;
	WriteFile(file, bytes, (DWORD)total, &written, NULL);
	CloseHandle(file);
}

static const char* iw_crash_exception_name(DWORD code)
{
	switch (code)
	{
	case EXCEPTION_ACCESS_VIOLATION: return "EXCEPTION_ACCESS_VIOLATION";
	case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "EXCEPTION_ARRAY_BOUNDS_EXCEEDED";
	case EXCEPTION_BREAKPOINT: return "EXCEPTION_BREAKPOINT";
	case EXCEPTION_DATATYPE_MISALIGNMENT: return "EXCEPTION_DATATYPE_MISALIGNMENT";
	case EXCEPTION_FLT_DIVIDE_BY_ZERO: return "EXCEPTION_FLT_DIVIDE_BY_ZERO";
	case EXCEPTION_FLT_INVALID_OPERATION: return "EXCEPTION_FLT_INVALID_OPERATION";
	case EXCEPTION_ILLEGAL_INSTRUCTION: return "EXCEPTION_ILLEGAL_INSTRUCTION";
	case EXCEPTION_IN_PAGE_ERROR: return "EXCEPTION_IN_PAGE_ERROR";
	case EXCEPTION_INT_DIVIDE_BY_ZERO: return "EXCEPTION_INT_DIVIDE_BY_ZERO";
	case EXCEPTION_INT_OVERFLOW: return "EXCEPTION_INT_OVERFLOW";
	case EXCEPTION_INVALID_HANDLE: return "EXCEPTION_INVALID_HANDLE";
	case EXCEPTION_NONCONTINUABLE_EXCEPTION: return "EXCEPTION_NONCONTINUABLE_EXCEPTION";
	case EXCEPTION_PRIV_INSTRUCTION: return "EXCEPTION_PRIV_INSTRUCTION";
	case EXCEPTION_STACK_OVERFLOW: return "EXCEPTION_STACK_OVERFLOW";
	case 0xE06D7363: return "C++ exception";
	case 0x406D1388: return "thread name (debugger)";
	default: return "";
	}
}

static void iw_crash_flush(void)
{
	if (crash_log != INVALID_HANDLE_VALUE) FlushFileBuffers(crash_log);
}

static void iw_crash_symbol_options(void)
{
	SymSetOptions(SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_FAIL_CRITICAL_ERRORS |
	              SYMOPT_NO_PROMPTS);
}

/* A file in the report folder, named for the application and the time, with the given extension. */
static void iw_crash_build_path(wchar_t* out, size_t cch, const wchar_t* extension)
{
	SYSTEMTIME st;
	GetLocalTime(&st);
	StringCchPrintfW(out, cch, L"%s\\%s-crash-%04u%02u%02u-%02u%02u%02u-%lu.%s", crash_report_dir, crash_app_name,
	                 st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, GetCurrentProcessId(), extension);
}

static bool iw_crash_is_writable(const wchar_t* dir)
{
	wchar_t probe[IW_CRASH_PATH];
	if (FAILED(StringCchPrintfW(probe, ARRAYSIZE(probe), L"%s\\iw-write-test-%lu-%lu.tmp", dir, GetCurrentProcessId(),
	                            GetTickCount())))
		return false;
	const HANDLE file = CreateFileW(probe, GENERIC_WRITE, 0, NULL, CREATE_NEW,
	                                FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
	if (file == INVALID_HANDLE_VALUE) return false;
	CloseHandle(file);
	return true;
}

/* The reports go beside the executable, or to the temporary folder when that folder is not writable. */
static void iw_crash_resolve_report_dir(void)
{
	const DWORD exe_length = GetModuleFileNameW(NULL, crash_exe_path, ARRAYSIZE(crash_exe_path));
	wchar_t* slash;
	size_t length;
	if (exe_length == 0 || exe_length >= ARRAYSIZE(crash_exe_path)) crash_exe_path[0] = L'\0';
	StringCchCopyW(crash_report_dir, ARRAYSIZE(crash_report_dir), crash_exe_path);
	slash = wcsrchr(crash_report_dir, L'\\');
	if (slash != NULL) *slash = L'\0';
	if (crash_report_dir[0] != L'\0' && iw_crash_is_writable(crash_report_dir)) return;

	if (GetTempPathW(MAX_PATH + 1, crash_report_dir) == 0) crash_report_dir[0] = L'\0';
	length = wcslen(crash_report_dir);
	if (length > 1 && crash_report_dir[length - 1] == L'\\') crash_report_dir[length - 1] = L'\0';
}

static void iw_crash_cache_version(void)
{
	DWORD ignored = 0;
	const DWORD size = GetFileVersionInfoSizeW(crash_exe_path, &ignored);
	iw_arena arena;
	iw_slice_u8 block;
	VS_FIXEDFILEINFO* fixed = NULL;
	UINT fixed_length = 0;
	if (size == 0) return;
	iw_arena_init_growable(&arena, IW_CRASH_PATH);
	block = iw_arena_bytes(&arena, size);
	if (block.p != NULL && GetFileVersionInfoW(crash_exe_path, 0, size, block.p) &&
	    VerQueryValueW(block.p, L"\\", (LPVOID*)&fixed, &fixed_length) && fixed != NULL)
	{
		snprintf(crash_version, sizeof crash_version, "%" PRIu32 ".%" PRIu32 ".%" PRIu32 ".%" PRIu32,
		         (uint32_t)HIWORD(fixed->dwFileVersionMS), (uint32_t)LOWORD(fixed->dwFileVersionMS),
		         (uint32_t)HIWORD(fixed->dwFileVersionLS), (uint32_t)LOWORD(fixed->dwFileVersionLS));
	}
	iw_arena_free(&arena);
}

static void iw_crash_write_header(const wchar_t* reason, DWORD faulting_thread_id)
{
	SYSTEMTIME st;
	char line[IW_CRASH_LINE];
	iw_text_buf text;
	GetLocalTime(&st);
	snprintf(line, sizeof line, "Reason:    %s\n", iw_crash_utf8(&text, reason));
	iw_crash_out(line);
	snprintf(line, sizeof line, "Image:     %s\n", iw_crash_utf8(&text, crash_exe_path));
	iw_crash_out(line);
	if (crash_version[0] != '\0')
	{
		snprintf(line, sizeof line, "Version:   %s\n", crash_version);
		iw_crash_out(line);
	}
	snprintf(line, sizeof line,
	         "Time:      %04" PRIu32 "-%02" PRIu32 "-%02" PRIu32 " %02" PRIu32 ":%02" PRIu32 ":%02" PRIu32 " (local)\n",
	         (uint32_t)st.wYear, (uint32_t)st.wMonth, (uint32_t)st.wDay, (uint32_t)st.wHour, (uint32_t)st.wMinute,
	         (uint32_t)st.wSecond);
	iw_crash_out(line);
	snprintf(line, sizeof line, "Process:   %" PRIu32 "    Faulting thread: %" PRIu32 "\n",
	         (uint32_t)GetCurrentProcessId(), (uint32_t)faulting_thread_id);
	iw_crash_out(line);
	snprintf(line, sizeof line, "Debugger:  %s\n", IsDebuggerPresent() ? "attached" : "none");
	iw_crash_out(line);
#ifdef _DEBUG
	iw_crash_out("Build:     Debug\n\n");
#else
	iw_crash_out("Build:     Release\n\n");
#endif
}

static void iw_crash_write_exception(const EXCEPTION_RECORD* record)
{
	char line[IW_CRASH_LINE];
	if (record == NULL) return;
	snprintf(line, sizeof line, "Exception: 0x%08" PRIx32 " %s\n", (uint32_t)record->ExceptionCode,
	         iw_crash_exception_name(record->ExceptionCode));
	iw_crash_out(line);
	snprintf(line, sizeof line, "Address:   %016" PRIx64 "\n", (uint64_t)(uintptr_t)record->ExceptionAddress);
	iw_crash_out(line);
	if ((record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION || record->ExceptionCode == EXCEPTION_IN_PAGE_ERROR) &&
	    record->NumberParameters >= 2)
	{
		const char* operation = "access";
		switch (record->ExceptionInformation[0])
		{
		case 0: operation = "read from"; break;
		case 1: operation = "write to"; break;
		case 8: operation = "execute at"; break;
		default: break;
		}
		snprintf(line, sizeof line, "Detail:    attempt to %s %016" PRIx64 "\n", operation,
		         (uint64_t)record->ExceptionInformation[1]);
		iw_crash_out(line);
	}
	iw_crash_out("\n");
}

static void iw_crash_write_registers(const CONTEXT* c)
{
	char line[IW_CRASH_LINE];
	iw_crash_out("Registers:\n");
#if defined(_M_IX86)
	snprintf(line, sizeof line, "  eax=%08" PRIx32 " ebx=%08" PRIx32 " ecx=%08" PRIx32 " edx=%08" PRIx32 "\n",
	         (uint32_t)c->Eax, (uint32_t)c->Ebx, (uint32_t)c->Ecx, (uint32_t)c->Edx);
	iw_crash_out(line);
	snprintf(line, sizeof line, "  esi=%08" PRIx32 " edi=%08" PRIx32 " ebp=%08" PRIx32 " esp=%08" PRIx32 "\n",
	         (uint32_t)c->Esi, (uint32_t)c->Edi, (uint32_t)c->Ebp, (uint32_t)c->Esp);
	iw_crash_out(line);
	snprintf(line, sizeof line, "  eip=%08" PRIx32 " eflags=%08" PRIx32 "\n\n", (uint32_t)c->Eip, (uint32_t)c->EFlags);
	iw_crash_out(line);
#else
	snprintf(line, sizeof line, "  rax=%016" PRIx64 " rbx=%016" PRIx64 " rcx=%016" PRIx64 " rdx=%016" PRIx64 "\n",
	         (uint64_t)c->Rax, (uint64_t)c->Rbx, (uint64_t)c->Rcx, (uint64_t)c->Rdx);
	iw_crash_out(line);
	snprintf(line, sizeof line, "  rsi=%016" PRIx64 " rdi=%016" PRIx64 " rbp=%016" PRIx64 " rsp=%016" PRIx64 "\n",
	         (uint64_t)c->Rsi, (uint64_t)c->Rdi, (uint64_t)c->Rbp, (uint64_t)c->Rsp);
	iw_crash_out(line);
	snprintf(line, sizeof line, "  r8 =%016" PRIx64 " r9 =%016" PRIx64 " r10=%016" PRIx64 " r11=%016" PRIx64 "\n",
	         (uint64_t)c->R8, (uint64_t)c->R9, (uint64_t)c->R10, (uint64_t)c->R11);
	iw_crash_out(line);
	snprintf(line, sizeof line, "  r12=%016" PRIx64 " r13=%016" PRIx64 " r14=%016" PRIx64 " r15=%016" PRIx64 "\n",
	         (uint64_t)c->R12, (uint64_t)c->R13, (uint64_t)c->R14, (uint64_t)c->R15);
	iw_crash_out(line);
	snprintf(line, sizeof line, "  rip=%016" PRIx64 " eflags=%08" PRIx32 "\n\n", (uint64_t)c->Rip, (uint32_t)c->EFlags);
	iw_crash_out(line);
#endif
}

/* The signature is the callback's own: dbghelp passes the name, base, size and context. */
static BOOL CALLBACK iw_crash_module(PCWSTR name, DWORD64 base, ULONG size, PVOID context)
{
	iw_text_buf text;
	char line[IW_CRASH_LINE];
	(void)context;
	snprintf(line, sizeof line, "  %016" PRIx64 "  %8" PRIu32 " KB  %s\n", base, (uint32_t)(size / 1024),
	         iw_crash_utf8(&text, name));
	iw_crash_out(line);
	return TRUE;
}

/* The stack, frame by frame, with each frame's symbol and source line. */
static void iw_crash_write_stack(CONTEXT* context, HANDLE thread)
{
	CONTEXT walk = *context;
	STACKFRAME64 frame = {0};
	const HANDLE process = GetCurrentProcess();
	DWORD machine;

#if defined(_M_IX86)
	machine = IMAGE_FILE_MACHINE_I386;
	frame.AddrPC.Offset = walk.Eip;
	frame.AddrFrame.Offset = walk.Ebp;
	frame.AddrStack.Offset = walk.Esp;
#else
	machine = IMAGE_FILE_MACHINE_AMD64;
	frame.AddrPC.Offset = walk.Rip;
	frame.AddrFrame.Offset = walk.Rbp;
	frame.AddrStack.Offset = walk.Rsp;
#endif
	frame.AddrPC.Mode = AddrModeFlat;
	frame.AddrFrame.Mode = AddrModeFlat;
	frame.AddrStack.Mode = AddrModeFlat;

	for (int i = 0; i < IW_CRASH_FRAMES; i++)
	{
		DWORD64 pc;
		char module_name[64] = "?";
		char source[IW_CRASH_LINE] = "";
		char line[IW_CRASH_LINE];
		_Alignas(8) uint8_t symbol_buffer[sizeof(SYMBOL_INFOW) + 1024 * sizeof(wchar_t)] = {0};
		SYMBOL_INFOW* symbol = (SYMBOL_INFOW*)symbol_buffer;
		IMAGEHLP_MODULEW64 module = {0};
		IMAGEHLP_LINEW64 location = {0};
		DWORD64 displacement = 0;
		DWORD line_displacement = 0;
		iw_text_buf text;

		if (!StackWalk64(machine, process, thread, &frame, &walk, NULL, SymFunctionTableAccess64, SymGetModuleBase64,
		                 NULL))
			break;
		if (frame.AddrPC.Offset == 0) break;
		pc = frame.AddrPC.Offset;

		module.SizeOfStruct = sizeof(module);
		if (SymGetModuleInfoW64(process, pc, &module))
			snprintf(module_name, sizeof module_name, "%s", iw_crash_utf8(&text, module.ModuleName));

		location.SizeOfStruct = sizeof(location);
		if (SymGetLineFromAddrW64(process, pc, &line_displacement, &location))
			snprintf(source, sizeof source, "   [%s @ %" PRIu32 "]", iw_crash_utf8(&text, location.FileName),
			         (uint32_t)location.LineNumber);

		symbol->SizeOfStruct = sizeof(SYMBOL_INFOW);
		symbol->MaxNameLen = 1023;
		if (SymFromAddrW(process, pc, &displacement, symbol))
			snprintf(line, sizeof line, "  #%-2d %016" PRIx64 "  %s!%s + 0x%" PRIx64 "%s\n", i, pc, module_name,
			         iw_crash_utf8(&text, symbol->Name), displacement, source);
		else snprintf(line, sizeof line, "  #%-2d %016" PRIx64 "  %s%s\n", i, pc, module_name, source);
		iw_crash_out(line);
	}
}

static void iw_crash_write_symbols(CONTEXT* context, HANDLE thread)
{
	const HANDLE process = GetCurrentProcess();
	if (!crash_symbols_ready)
	{
		iw_crash_symbol_options();
		SymInitializeW(process, crash_report_dir, TRUE);
	}
	else
	{
		SymRefreshModuleList(process);
	}

	iw_crash_out("Stack:\n");
	iw_crash_write_stack(context, thread);

	iw_crash_out("\nLoaded modules:\n");
	EnumerateLoadedModulesW64(process, iw_crash_module, NULL);

	if (!crash_symbols_ready) SymCleanup(process);
}

static void iw_crash_write_minidump(EXCEPTION_POINTERS* pointers, DWORD faulting_thread_id)
{
	MINIDUMP_EXCEPTION_INFORMATION info = {0};
	MINIDUMP_TYPE type;
	HANDLE file;
	char line[IW_CRASH_LINE];
	iw_text_buf text;
	iw_crash_build_path(crash_dump_path, ARRAYSIZE(crash_dump_path), L"dmp");
	file = CreateFileW(crash_dump_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE) return;

	info.ThreadId = faulting_thread_id;
	info.ExceptionPointers = pointers;
	info.ClientPointers = FALSE;
	type = (MINIDUMP_TYPE)(MiniDumpWithDataSegs | MiniDumpWithHandleData | MiniDumpWithUnloadedModules |
	                       MiniDumpWithProcessThreadData);
	if (MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file, type, pointers != NULL ? &info : NULL, NULL,
	                      NULL))
	{
		snprintf(line, sizeof line, "\nMinidump: %s\n", iw_crash_utf8(&text, crash_dump_path));
		iw_crash_out(line);
	}
	CloseHandle(file);
}

/* The one path every report takes. Runs on the report thread, or on the faulting thread when that thread is gone. */
static void iw_crash_report_core(const wchar_t* reason, EXCEPTION_POINTERS* pointers, HANDLE faulting_thread,
                                 DWORD faulting_thread_id, CONTEXT* context, wchar_t* log_path, size_t cch)
{
	static const char banner[] = "ImageWalker crash report\r\n========================\r\n\r\n";
	DWORD written = 0;

	iw_crash_build_path(log_path, cch, L"log");
	crash_log = CreateFileW(log_path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
	                        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, NULL);
	if (crash_log != INVALID_HANDLE_VALUE) WriteFile(crash_log, banner, (DWORD)(sizeof(banner) - 1), &written, NULL);

	/* What needs no symbols goes out first, so a report survives even if dbghelp cannot cope with the damage. */
	iw_crash_write_header(reason, faulting_thread_id);
	if (pointers != NULL) iw_crash_write_exception(pointers->ExceptionRecord);
	iw_crash_write_registers(context);
	iw_crash_flush();

	__try
	{
		iw_crash_write_symbols(context, faulting_thread);
	}
	__except (EXCEPTION_EXECUTE_HANDLER)
	{
		char line[IW_CRASH_LINE];
		const DWORD code = GetExceptionCode();
		snprintf(line, sizeof line, "\n(symbol lookup failed: 0x%08" PRIx32 ")\n", (uint32_t)code);
		iw_crash_out(line);
	}
	iw_crash_flush();

	__try
	{
		iw_crash_write_minidump(pointers, faulting_thread_id);
	}
	__except (EXCEPTION_EXECUTE_HANDLER)
	{
		char line[IW_CRASH_LINE];
		const DWORD code = GetExceptionCode();
		snprintf(line, sizeof line, "\n(minidump failed: 0x%08" PRIx32 ")\n", (uint32_t)code);
		iw_crash_out(line);
	}

	if (crash_log != INVALID_HANDLE_VALUE)
	{
		FlushFileBuffers(crash_log);
		CloseHandle(crash_log);
		crash_log = INVALID_HANDLE_VALUE;
	}
}

static void iw_crash_run_pending(void)
{
	iw_crash_report_core(crash_pending.reason, crash_pending.pointers, crash_pending.thread, crash_pending.thread_id,
	                     &crash_pending.context, crash_pending.log_path, ARRAYSIZE(crash_pending.log_path));
	if (crash_pending.thread != NULL)
	{
		CloseHandle(crash_pending.thread);
		crash_pending.thread = NULL;
	}
}

/* Shown from the report thread, never the faulting one: a message box needs a working stack and pumps messages back
   into the window procedure that is still mid-fault. */
static void iw_crash_show_message(void)
{
	wchar_t message[ARRAYSIZE(crash_pending.reason) + IW_CRASH_PATH + 256];
	StringCchPrintfW(message, ARRAYSIZE(message), L"%s has stopped: %s\n\nA report was written to:\n%s", crash_app_name,
	                 crash_pending.reason, crash_pending.log_path);
	MessageBoxW(NULL, message, crash_app_name, MB_OK | MB_ICONERROR | MB_TASKMODAL | MB_SETFOREGROUND);
}

static DWORD WINAPI iw_crash_report_thread_main(LPVOID parameter)
{
	(void)parameter;
	if (WaitForSingleObject(crash_request_event, INFINITE) == WAIT_OBJECT_0)
	{
		iw_crash_run_pending();
		SetEvent(crash_done_event);
		iw_crash_show_message();
		return 0;
	}
	SetEvent(crash_done_event);
	return 0;
}

static void iw_crash_report_and_notify(const wchar_t* reason, EXCEPTION_POINTERS* pointers)
{
	bool thread_alive;
	/* One report per process: a second faulting thread parks rather than unwinding into a half-written report. */
	if (InterlockedExchange(&crash_reporting, 1) != 0)
	{
		if (GetCurrentThreadId() == crash_report_thread_id) return;
		if (crash_report_thread != NULL && WaitForSingleObject(crash_report_thread, 0) == WAIT_TIMEOUT)
			WaitForSingleObject(crash_report_thread, INFINITE);
		else Sleep(IW_CRASH_PARK);
		return;
	}

	StringCchCopyW(crash_pending.reason, ARRAYSIZE(crash_pending.reason), reason != NULL ? reason : L"");
	crash_pending.pointers = pointers;
	crash_pending.thread_id = GetCurrentThreadId();
	crash_pending.thread = NULL;
	DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &crash_pending.thread, 0, FALSE,
	                DUPLICATE_SAME_ACCESS);
	if (pointers != NULL && pointers->ContextRecord != NULL) crash_pending.context = *pointers->ContextRecord;
	else RtlCaptureContext(&crash_pending.context);

	thread_alive = crash_report_thread != NULL && WaitForSingleObject(crash_report_thread, 0) == WAIT_TIMEOUT;
	if (thread_alive && crash_request_event != NULL && crash_done_event != NULL && SetEvent(crash_request_event))
	{
		if (WaitForSingleObject(crash_done_event, IW_CRASH_WAIT) == WAIT_OBJECT_0)
			WaitForSingleObject(crash_report_thread, INFINITE);
	}
	else
	{
		iw_crash_run_pending();
		iw_crash_show_message();
	}
}

static LONG WINAPI iw_crash_unhandled(EXCEPTION_POINTERS* pointers)
{
	iw_crash_report_and_notify(L"unhandled exception", pointers);
	return EXCEPTION_EXECUTE_HANDLER;
}

/* A fault inside a window procedure never reaches the unhandled filter: the kernel's user-callback frame turns it into
   a fatal exception. Only the two codes nothing can recover from are reported here. */
static LONG CALLBACK iw_crash_fatal_fault(EXCEPTION_POINTERS* pointers)
{
	switch (pointers->ExceptionRecord->ExceptionCode)
	{
	case EXCEPTION_STACK_OVERFLOW:
	case 0xC000041D: /* STATUS_FATAL_USER_CALLBACK_EXCEPTION */ break;
	default: return EXCEPTION_CONTINUE_SEARCH;
	}
	if (IsDebuggerPresent()) return EXCEPTION_CONTINUE_SEARCH;
	iw_crash_report_and_notify(L"hardware fault", pointers);
	return EXCEPTION_CONTINUE_SEARCH;
}

static void __cdecl iw_crash_on_pure_call(void)
{
	iw_crash_report_and_notify(L"pure virtual function call", NULL);
	_exit(3);
}

/* The CRT's own signature: its line is an unsigned int, which is converted at once. */
static void __cdecl iw_crash_invalid_parameter(const wchar_t* expression, const wchar_t* function, const wchar_t* file,
                                               unsigned int line, uintptr_t reserved)
{
	wchar_t detail[1024];
	(void)reserved;
	StringCchPrintfW(detail, ARRAYSIZE(detail), L"invalid CRT parameter: %s in %s (%s:%u)",
	                 expression != NULL ? expression : L"?", function != NULL ? function : L"?",
	                 file != NULL ? file : L"?", line);
	iw_crash_report_and_notify(detail, NULL);
	_exit(3);
}

static void __cdecl iw_crash_on_abort(int signal_number)
{
	(void)signal_number;
	iw_crash_report_and_notify(L"abort() called", NULL);
	_exit(3);
}

/* Logs every C++ throw as it happens, so an exception an outer catch swallows still leaves a trace. */
static LONG CALLBACK iw_crash_trace_throw(EXCEPTION_POINTERS* pointers)
{
	if (pointers->ExceptionRecord->ExceptionCode == 0xE06D7363 && crash_reporting == 0)
	{
		void* frames[24] = {NULL};
		const USHORT count = RtlCaptureStackBackTrace(0, (ULONG)ARRAYSIZE(frames), frames, NULL);
		char text[256];
		snprintf(text, sizeof text, "C++ throw on thread %" PRIu32 ":", (uint32_t)GetCurrentThreadId());
		iw_crash_trace_line(text);
		for (uint32_t i = 0; i < (uint32_t)count; ++i)
		{
			snprintf(text, sizeof text, "    %p", frames[i]);
			iw_crash_trace_line(text);
		}
	}
	return EXCEPTION_CONTINUE_SEARCH;
}

void iw_crash_install(iw_string app_name)
{
	wchar_t wide[256];
	wchar_t value[8] = {0};
	HMODULE kernel32;
	char text[256];
	iw_text_buf name;

	if (iw_text_wide_into(app_name, wide, ARRAYSIZE(wide)) != 0)
		StringCchCopyW(crash_app_name, ARRAYSIZE(crash_app_name), wide);

	iw_crash_resolve_report_dir();
	iw_crash_cache_version();

	/* Loaded and initialised now, not at fault time: the faulting thread parks holding whatever locks it held. */
	LoadLibraryW(L"dbghelp.dll");
	LoadLibraryW(L"dbgcore.dll");
	iw_crash_symbol_options();
	crash_symbols_ready = SymInitializeW(GetCurrentProcess(), crash_report_dir, TRUE) != FALSE;

	crash_request_event = CreateEventW(NULL, FALSE, FALSE, NULL);
	crash_done_event = CreateEventW(NULL, FALSE, FALSE, NULL);
	crash_report_thread = CreateThread(NULL, IW_CRASH_STACK, iw_crash_report_thread_main, NULL, 0,
	                                   &crash_report_thread_id);

	crash_trace = GetEnvironmentVariableW(L"IW_TRACE", value, ARRAYSIZE(value)) > 0 && value[0] == L'1';
	crash_trace_throw = GetEnvironmentVariableW(L"IW_TRACE_THROW", value, ARRAYSIZE(value)) > 0 && value[0] == L'1';
	StringCchPrintfW(crash_trace_path, ARRAYSIZE(crash_trace_path), L"%s\\%s-trace.log", crash_report_dir,
	                 crash_app_name);

	SetUnhandledExceptionFilter(iw_crash_unhandled);
	AddVectoredExceptionHandler(0, iw_crash_fatal_fault);
	_set_purecall_handler(iw_crash_on_pure_call);
	_set_invalid_parameter_handler(iw_crash_invalid_parameter);
	signal(SIGABRT, iw_crash_on_abort);
	_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);

	/* Without this a fault inside a window procedure is swallowed by the kernel's user-callback frame. */
	kernel32 = GetModuleHandleW(L"kernel32.dll");
	if (kernel32 != NULL)
	{
		const iw_crash_policy_fn set_policy = (iw_crash_policy_fn)GetProcAddress(kernel32,
		                                                                         "SetProcessUserModeExceptionPolicy");
		if (set_policy != NULL) set_policy(0);
	}

	if (crash_trace_throw)
	{
		crash_trace = true;
		AddVectoredExceptionHandler(1, iw_crash_trace_throw);
	}

	snprintf(text, sizeof text, "---- %s started, pid %" PRIu32 " ----", iw_crash_utf8(&name, crash_app_name),
	         (uint32_t)GetCurrentProcessId());
	iw_crash_trace_line(text);
}

/* Nothing to install: C has no per-thread terminate handler, and the unhandled-exception filter is process-wide. */
void iw_crash_install_for_thread(void)
{
}

void iw_crash_report(iw_string reason)
{
	wchar_t wide[IW_CRASH_PATH];
	const wchar_t* text = L"requested report";
	if (crash_reporting != 0) return;
	if (reason.p != NULL && (iw_text_wide_into(reason, wide, ARRAYSIZE(wide)) != 0 || reason.len == 0)) text = wide;
	iw_crash_report_and_notify(text, NULL);
}
