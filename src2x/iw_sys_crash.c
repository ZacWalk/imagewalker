/* ImageWalker 2.0, 2.2 and 2.3 in C: the crash reporter. A fault writes <app>-crash-YYYYMMDD-HHMMSS-<pid>.log and a
   minidump .dmp beside the executable (or in %TEMP% when that folder is not writable), and then a message box says where
   the report is. This is the legacy crashreport.h, in C.

   The fault path allocates nothing of the reporter's own: the report's lines are formatted into the static buffers of the
   state, and the report is written by a thread created at start-up, since the faulting thread may have no stack left. Text
   is written in UTF-8. Symbols and the minidump run under an SEH guard, which lives in iw_sys_crash_seh_win.c with the
   C runtime's invalid-parameter handler, the two places that need compiler extensions. */

#include "iw_sys.h"

#include <dbghelp.h>
#include <inttypes.h>
#include <process.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <winver.h>

/* Fenced in iw_sys_crash_seh_win.c. */
bool iw_crash_guarded(void (*fn)(void* ctx), void* ctx, DWORD* code);
void iw_crash_install_invalid_parameter(void);

#define IW_CRASH_STACK_FRAMES 96
#define IW_CRASH_REPORT_THREAD_STACK (512 * 1024)
#define IW_CRASH_REQUEST_WAIT_MS 60000
#define IW_CRASH_SLEEP_MS 90000
#define IW_CRASH_TRACE_BUFFER 2048
#define IW_CRASH_UTF8_BUFFER 4096

static iw_crash_state* crash_state = NULL;

/* ---- Output ---------------------------------------------------------------------------------------------------------------- */

static bool crash_handle_ok(HANDLE handle)
{
	return handle != NULL && handle != INVALID_HANDLE_VALUE;
}

/* Writes the line that snprintf put in c->line, which it has measured as n characters. */
static void crash_emit(iw_crash_state* c, int n)
{
	if (n <= 0) return;
	const size_t length = (size_t)n < sizeof c->line ? (size_t)n : sizeof c->line - 1;
	OutputDebugStringA(c->line);
	if (crash_handle_ok(c->report_file))
	{
		DWORD written = 0;
		WriteFile(c->report_file, c->line, (DWORD)length, &written, NULL);
	}
}

/* A wide text as UTF-8 in out, NUL terminated; empty when it does not fit. */
static void crash_utf8(const wchar_t* text, char* out, size_t capacity)
{
	out[0] = 0;
	if (text == NULL || capacity == 0) return;
	if (WideCharToMultiByte(CP_UTF8, 0, text, -1, out, (int)capacity, NULL, NULL) <= 0)
	{
		out[0] = 0;
		out[capacity - 1] = 0;
	}
}

/* ---- Paths --------------------------------------------------------------------------------------------------------------- */

static bool crash_is_writable(const wchar_t* dir)
{
	wchar_t probe[4096];
	if (swprintf_s(probe, 4096, L"%ls\\iw-write-test.tmp", dir) < 0) return false;
	const HANDLE file = CreateFileW(probe, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
	                                FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
	if (!crash_handle_ok(file)) return false;
	CloseHandle(file);
	return true;
}

static void crash_resolve_report_dir(iw_crash_state* c)
{
	/* Truncation returns the buffer size, and a partial path is worse than none. */
	const DWORD length = GetModuleFileNameW(NULL, c->exe_path, 4096);
	if (length == 0 || length >= 4096) c->exe_path[0] = 0;

	wcscpy_s(c->report_dir, 4096, c->exe_path);
	wchar_t* slash = wcsrchr(c->report_dir, L'\\');
	if (slash != NULL) *slash = 0;

	if (c->report_dir[0] != 0 && crash_is_writable(c->report_dir)) return;

	if (GetTempPathW(MAX_PATH + 1, c->report_dir) == 0) c->report_dir[0] = 0;
	const size_t len = wcslen(c->report_dir);
	if (len > 1 && c->report_dir[len - 1] == L'\\') c->report_dir[len - 1] = 0;
}

/* <report dir>\<app>-crash-YYYYMMDD-HHMMSS-<pid>.<extension> */
static void crash_build_path(iw_crash_state* c, wchar_t* out, size_t capacity, const wchar_t* extension)
{
	SYSTEMTIME now;
	GetLocalTime(&now);
	swprintf_s(
		out, capacity,
		L"%ls\\%ls-crash-%04" PRIu32 L"%02" PRIu32 L"%02" PRIu32 L"-%02" PRIu32 L"%02" PRIu32 L"%02" PRIu32 L"-%" PRIu32 L".%ls",
		c->report_dir, c->app_name, (uint32_t)now.wYear, (uint32_t)now.wMonth, (uint32_t)now.wDay, (uint32_t)now.wHour,
		(uint32_t)now.wMinute, (uint32_t)now.wSecond, (uint32_t)GetCurrentProcessId(), extension);
}

static void crash_cache_version(iw_crash_state* c)
{
	DWORD ignored = 0;
	const DWORD size = GetFileVersionInfoSizeW(c->exe_path, &ignored);
	if (size == 0) return;

	iw_arena scratch;
	iw_arena_init_growable(&scratch, 0);
	uint8_t* block = (uint8_t*)iw_arena_alloc(&scratch, size, 8);
	VS_FIXEDFILEINFO* fixed = NULL;
	UINT fixed_length = 0;
	if (block != NULL && GetFileVersionInfoW(c->exe_path, 0, size, block) &&
	    VerQueryValueW(block, L"\\", (LPVOID*)&fixed, &fixed_length) && fixed != NULL)
	{
		snprintf(c->version, sizeof c->version, "%" PRIu32 ".%" PRIu32 ".%" PRIu32 ".%" PRIu32,
		         (uint32_t)HIWORD(fixed->dwFileVersionMS), (uint32_t)LOWORD(fixed->dwFileVersionMS),
		         (uint32_t)HIWORD(fixed->dwFileVersionLS), (uint32_t)LOWORD(fixed->dwFileVersionLS));
	}
	iw_arena_free(&scratch);
}

/* ---- Report text -------------------------------------------------------------------------------------------------------------- */

static const char* crash_exception_name(DWORD code)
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

static BOOL CALLBACK crash_module_callback(PCWSTR name, DWORD64 base, ULONG size, PVOID context)
{
	iw_crash_state* c = (iw_crash_state*)context;
	char utf8[IW_CRASH_UTF8_BUFFER];
	crash_utf8(name, utf8, sizeof utf8);
	const int n = snprintf(c->line, sizeof c->line, "  %016" PRIx64 "  %8" PRIu32 " KB  %s\n", (uint64_t)base,
	                       (uint32_t)size / 1024, utf8);
	crash_emit(c, n);
	return TRUE;
}

/* The frames of the stack, from the thread's context. Each frame is one line, the source line after it when dbghelp
   knows one. */
static void crash_write_stack(iw_crash_state* c, const CONTEXT* context, HANDLE thread)
{
	CONTEXT walk = *context;
	STACKFRAME64 frame;
	memset(&frame, 0, sizeof frame);
#if defined(_M_IX86)
	const DWORD machine = IMAGE_FILE_MACHINE_I386;
	frame.AddrPC.Offset = walk.Eip;
	frame.AddrFrame.Offset = walk.Ebp;
	frame.AddrStack.Offset = walk.Esp;
#else
	const DWORD machine = IMAGE_FILE_MACHINE_AMD64;
	frame.AddrPC.Offset = walk.Rip;
	frame.AddrFrame.Offset = walk.Rbp;
	frame.AddrStack.Offset = walk.Rsp;
#endif
	frame.AddrPC.Mode = AddrModeFlat;
	frame.AddrFrame.Mode = AddrModeFlat;
	frame.AddrStack.Mode = AddrModeFlat;

	const HANDLE process = GetCurrentProcess();
	for (int i = 0; i < IW_CRASH_STACK_FRAMES; ++i)
	{
		if (!StackWalk64(machine, process, thread, &frame, &walk, NULL, SymFunctionTableAccess64, SymGetModuleBase64,
		                 NULL))
			break;
		if (frame.AddrPC.Offset == 0) break;

		const DWORD64 pc = frame.AddrPC.Offset;
		char module_name[64];
		strcpy_s(module_name, sizeof module_name, "?");
		IMAGEHLP_MODULEW64 mod;
		memset(&mod, 0, sizeof mod);
		mod.SizeOfStruct = sizeof mod;
		if (SymGetModuleInfoW64(process, pc, &mod)) crash_utf8(mod.ModuleName, module_name, sizeof module_name);

		union
		{
			SYMBOL_INFO info;
			char bytes[sizeof(SYMBOL_INFO) + 1024];
		} symbol_storage;
		memset(&symbol_storage, 0, sizeof symbol_storage);
		SYMBOL_INFO* symbol = &symbol_storage.info;
		symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
		symbol->MaxNameLen = 1023;

		DWORD64 displacement = 0;
		int n;
		if (SymFromAddr(process, pc, &displacement, symbol))
			n = snprintf(c->line, sizeof c->line, "  #%-2d %016" PRIx64 "  %s!%s + 0x%" PRIx64, i, (uint64_t)pc,
			             module_name, symbol->Name, (uint64_t)displacement);
		else n = snprintf(c->line, sizeof c->line, "  #%-2d %016" PRIx64 "  %s", i, (uint64_t)pc, module_name);
		crash_emit(c, n);

		IMAGEHLP_LINE64 line;
		memset(&line, 0, sizeof line);
		line.SizeOfStruct = sizeof line;
		DWORD line_displacement = 0;
		if (SymGetLineFromAddr64(process, pc, &line_displacement, &line))
		{
			n = snprintf(c->line, sizeof c->line, "   [%s @ %" PRIu32 "]", line.FileName, (uint32_t)line.LineNumber);
			crash_emit(c, n);
		}
		crash_emit(c, snprintf(c->line, sizeof c->line, "\n"));
	}
}

static void crash_write_registers(iw_crash_state* c, const CONTEXT* context)
{
	crash_emit(c, snprintf(c->line, sizeof c->line, "Registers:\n"));
#if defined(_M_IX86)
	crash_emit(c, snprintf(c->line, sizeof c->line,
	                       "  eax=%08" PRIx32 " ebx=%08" PRIx32 " ecx=%08" PRIx32 " edx=%08" PRIx32 "\n",
	                       (uint32_t)context->Eax, (uint32_t)context->Ebx, (uint32_t)context->Ecx,
	                       (uint32_t)context->Edx));
	crash_emit(c, snprintf(c->line, sizeof c->line,
	                       "  esi=%08" PRIx32 " edi=%08" PRIx32 " ebp=%08" PRIx32 " esp=%08" PRIx32 "\n",
	                       (uint32_t)context->Esi, (uint32_t)context->Edi, (uint32_t)context->Ebp,
	                       (uint32_t)context->Esp));
	crash_emit(c, snprintf(c->line, sizeof c->line, "  eip=%08" PRIx32 " eflags=%08" PRIx32 "\n\n",
	                       (uint32_t)context->Eip, (uint32_t)context->EFlags));
#else
	crash_emit(c, snprintf(c->line, sizeof c->line,
	                       "  rax=%016" PRIx64 " rbx=%016" PRIx64 " rcx=%016" PRIx64 " rdx=%016" PRIx64 "\n",
	                       (uint64_t)context->Rax, (uint64_t)context->Rbx, (uint64_t)context->Rcx,
	                       (uint64_t)context->Rdx));
	crash_emit(c, snprintf(c->line, sizeof c->line,
	                       "  rsi=%016" PRIx64 " rdi=%016" PRIx64 " rbp=%016" PRIx64 " rsp=%016" PRIx64 "\n",
	                       (uint64_t)context->Rsi, (uint64_t)context->Rdi, (uint64_t)context->Rbp,
	                       (uint64_t)context->Rsp));
	crash_emit(c,
	           snprintf(c->line, sizeof c->line,
	                    "  r8 =%016" PRIx64 " r9 =%016" PRIx64 " r10=%016" PRIx64 " r11=%016" PRIx64 "\n",
	                    (uint64_t)context->R8, (uint64_t)context->R9, (uint64_t)context->R10, (uint64_t)context->R11));
	crash_emit(c, snprintf(c->line, sizeof c->line,
	                       "  r12=%016" PRIx64 " r13=%016" PRIx64 " r14=%016" PRIx64 " r15=%016" PRIx64 "\n",
	                       (uint64_t)context->R12, (uint64_t)context->R13, (uint64_t)context->R14,
	                       (uint64_t)context->R15));
	crash_emit(c, snprintf(c->line, sizeof c->line, "  rip=%016" PRIx64 " eflags=%08" PRIx32 "\n\n",
	                       (uint64_t)context->Rip, (uint32_t)context->EFlags));
#endif
}

static void crash_write_exception(iw_crash_state* c, const EXCEPTION_RECORD* record)
{
	if (record == NULL) return;
	crash_emit(c, snprintf(c->line, sizeof c->line, "Exception: 0x%08" PRIx32 " %s\n", (uint32_t)record->ExceptionCode,
	                       crash_exception_name(record->ExceptionCode)));
	crash_emit(c, snprintf(c->line, sizeof c->line, "Address:   %016" PRIx64 "\n",
	                       (uint64_t)(uintptr_t)record->ExceptionAddress));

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
		crash_emit(c, snprintf(c->line, sizeof c->line, "Detail:    attempt to %s %016" PRIx64 "\n", operation,
		                       (uint64_t)record->ExceptionInformation[1]));
	}
	crash_emit(c, snprintf(c->line, sizeof c->line, "\n"));
}

static void crash_write_header(iw_crash_state* c, const wchar_t* reason, DWORD thread_id)
{
	char utf8[IW_CRASH_UTF8_BUFFER];
	SYSTEMTIME now;
	GetLocalTime(&now);

	crash_utf8(reason, utf8, sizeof utf8);
	crash_emit(c, snprintf(c->line, sizeof c->line, "Reason:    %s\n", utf8));
	crash_utf8(c->exe_path, utf8, sizeof utf8);
	crash_emit(c, snprintf(c->line, sizeof c->line, "Image:     %s\n", utf8));
	if (c->version[0] != 0) crash_emit(c, snprintf(c->line, sizeof c->line, "Version:   %s\n", c->version));
	crash_emit(c, snprintf(c->line, sizeof c->line,
	                       "Time:      %04" PRIu32 "-%02" PRIu32 "-%02" PRIu32 " %02" PRIu32 ":%02" PRIu32 ":%02" PRIu32
	                       " (local)\n",
	                       (uint32_t)now.wYear, (uint32_t)now.wMonth, (uint32_t)now.wDay, (uint32_t)now.wHour,
	                       (uint32_t)now.wMinute, (uint32_t)now.wSecond));
	crash_emit(c, snprintf(c->line, sizeof c->line, "Process:   %" PRIu32 "    Faulting thread: %" PRIu32 "\n",
	                       (uint32_t)GetCurrentProcessId(), (uint32_t)thread_id));
	crash_emit(c, snprintf(c->line, sizeof c->line, "Debugger:  %s\n", IsDebuggerPresent() ? "attached" : "none"));
#ifdef _DEBUG
	crash_emit(c, snprintf(c->line, sizeof c->line, "Build:     Debug\n"));
#else
	crash_emit(c, snprintf(c->line, sizeof c->line, "Build:     Release\n"));
#endif
	crash_emit(c, snprintf(c->line, sizeof c->line, "\n"));
}

/* The symbol part of the report, which runs under the guard: the stack and the loaded modules. */
typedef struct crash_stack_job
{
	iw_crash_state* c;
	const CONTEXT* context;
	HANDLE thread;
} crash_stack_job;

static void crash_symbol_part(void* arg)
{
	crash_stack_job* job = (crash_stack_job*)arg;
	iw_crash_state* c = job->c;
	const HANDLE process = GetCurrentProcess();
	/* Installation has normally initialised the symbols, so no module loads at fault time; else it is done now. */
	if (!c->symbols)
	{
		SymSetOptions(SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_FAIL_CRITICAL_ERRORS |
		              SYMOPT_NO_PROMPTS);
		SymInitializeW(process, c->report_dir, TRUE);
	}
	else
	{
		SymRefreshModuleList(process);
	}

	crash_emit(c, snprintf(c->line, sizeof c->line, "Stack:\n"));
	crash_write_stack(c, job->context, job->thread);
	crash_emit(c, snprintf(c->line, sizeof c->line, "\nLoaded modules:\n"));
	EnumerateLoadedModulesW64(process, crash_module_callback, c);

	if (!c->symbols) SymCleanup(process);
}

typedef struct crash_dump_job
{
	iw_crash_state* c;
	EXCEPTION_POINTERS* pointers;
	DWORD thread_id;
} crash_dump_job;

static void crash_minidump_part(void* arg)
{
	crash_dump_job* job = (crash_dump_job*)arg;
	iw_crash_state* c = job->c;
	wchar_t path[4096];
	crash_build_path(c, path, 4096, L"dmp");

	const HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (!crash_handle_ok(file)) return;

	MINIDUMP_EXCEPTION_INFORMATION info;
	memset(&info, 0, sizeof info);
	info.ThreadId = job->thread_id;
	info.ExceptionPointers = job->pointers;
	info.ClientPointers = FALSE;

	const MINIDUMP_TYPE type = (MINIDUMP_TYPE)(MiniDumpWithDataSegs | MiniDumpWithHandleData |
	                                           MiniDumpWithUnloadedModules | MiniDumpWithProcessThreadData);
	if (MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file, type, job->pointers != NULL ? &info : NULL,
	                      NULL, NULL))
	{
		char utf8[IW_CRASH_UTF8_BUFFER];
		crash_utf8(path, utf8, sizeof utf8);
		crash_emit(c, snprintf(c->line, sizeof c->line, "\nMinidump: %s\n", utf8));
	}
	CloseHandle(file);
}

/* One report, written to <report dir>\<app>-crash-<time>-<pid>.log. The first thing in it is the banner, then the parts
   that need no symbols, so a report survives a dbghelp that cannot cope with the damage. */
static void crash_write_report(iw_crash_state* c, const wchar_t* reason, EXCEPTION_POINTERS* pointers, HANDLE thread,
                               DWORD thread_id, CONTEXT* context, wchar_t* log_path, size_t capacity)
{
	crash_build_path(c, log_path, capacity, L"log");
	c->report_file = CreateFileW(log_path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
	                             CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, NULL);

	crash_emit(c, snprintf(c->line, sizeof c->line, "ImageWalker crash report\r\n========================\r\n\r\n"));
	crash_write_header(c, reason, thread_id);
	if (pointers != NULL) crash_write_exception(c, pointers->ExceptionRecord);
	crash_write_registers(c, context);
	if (crash_handle_ok(c->report_file)) FlushFileBuffers(c->report_file);

	crash_stack_job job = {c, context, thread};
	DWORD code = 0;
	if (!iw_crash_guarded(crash_symbol_part, &job, &code))
		crash_emit(c, snprintf(c->line, sizeof c->line, "\n(symbol lookup failed: 0x%08" PRIx32 ")\n", (uint32_t)code));
	if (crash_handle_ok(c->report_file)) FlushFileBuffers(c->report_file);

	crash_dump_job dump = {c, pointers, thread_id};
	if (!iw_crash_guarded(crash_minidump_part, &dump, &code))
		crash_emit(c, snprintf(c->line, sizeof c->line, "\n(minidump failed: 0x%08" PRIx32 ")\n", (uint32_t)code));

	if (crash_handle_ok(c->report_file))
	{
		FlushFileBuffers(c->report_file);
		CloseHandle(c->report_file);
	}
	c->report_file = INVALID_HANDLE_VALUE;
}

/* ---- Dispatch -------------------------------------------------------------------------------------------------------------- */

static void crash_copy_reason(iw_crash_state* c, const wchar_t* reason)
{
	size_t i = 0;
	for (; reason != NULL && reason[i] != 0 && i + 1 < sizeof c->pending.reason / sizeof c->pending.reason[0]; ++i)
		c->pending.reason[i] = reason[i];
	c->pending.reason[i] = 0;
}

static void crash_run_pending(iw_crash_state* c)
{
	/* The faulting thread waits on done_event, so its context and stack are stable while the report is written. */
	crash_write_report(c, c->pending.reason, c->pending.pointers, c->pending.thread, c->pending.thread_id,
	                   &c->pending.context, c->pending.log_path,
	                   sizeof c->pending.log_path / sizeof c->pending.log_path[0]);
}

/* Shown on the report thread, not the faulting one: a message box needs a working stack, and it pumps messages. */
static void crash_show_message(iw_crash_state* c)
{
	swprintf_s(c->message, sizeof c->message / sizeof c->message[0],
	           L"%ls has stopped: %ls\n\nA report was written to:\n%ls", c->app_name, c->pending.reason,
	           c->pending.log_path);
	MessageBoxW(NULL, c->message, c->app_name, MB_OK | MB_ICONERROR | MB_TASKMODAL | MB_SETFOREGROUND);
}

static DWORD WINAPI crash_report_thread(LPVOID arg)
{
	iw_crash_state* c = (iw_crash_state*)arg;
	if (WaitForSingleObject(c->request_event, INFINITE) == WAIT_OBJECT_0)
	{
		crash_run_pending(c);
		SetEvent(c->done_event);
		crash_show_message(c);
		return 0;
	}
	SetEvent(c->done_event);
	return 0;
}

/* Reports the fault. One report per process: a second faulting thread parks, and a second fault on the reporting thread
   returns, since waiting there would wait on itself. */
static void crash_report_and_notify(iw_crash_state* c, const wchar_t* reason, EXCEPTION_POINTERS* pointers)
{
	if (InterlockedExchange(&c->reporting, 1) != 0)
	{
		if (GetCurrentThreadId() == c->report_thread_id) return;
		if (c->report_thread != NULL && WaitForSingleObject(c->report_thread, 0) == WAIT_TIMEOUT)
			WaitForSingleObject(c->report_thread, INFINITE);
		else Sleep(IW_CRASH_SLEEP_MS);
		return;
	}

	crash_copy_reason(c, reason);
	c->pending.pointers = pointers;
	c->pending.thread_id = GetCurrentThreadId();
	c->pending.thread = NULL;
	DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &c->pending.thread, 0, FALSE,
	                DUPLICATE_SAME_ACCESS);
	if (pointers != NULL && pointers->ContextRecord != NULL) c->pending.context = *pointers->ContextRecord;
	else RtlCaptureContext(&c->pending.context);

	/* The thread serves exactly one request, so a finished thread means nobody is left to hand the report to. */
	const bool thread_alive = c->report_thread != NULL && WaitForSingleObject(c->report_thread, 0) == WAIT_TIMEOUT;
	if (thread_alive && c->request_event != NULL && c->done_event != NULL && SetEvent(c->request_event))
	{
		if (WaitForSingleObject(c->done_event, IW_CRASH_REQUEST_WAIT_MS) == WAIT_OBJECT_0)
			WaitForSingleObject(c->report_thread, INFINITE);
	}
	else
	{
		crash_run_pending(c);
		crash_show_message(c);
	}
}

static LONG WINAPI crash_unhandled(EXCEPTION_POINTERS* pointers)
{
	crash_report_and_notify(crash_state, L"unhandled exception", pointers);
	return EXCEPTION_EXECUTE_HANDLER;
}

/* A fault raised inside a window procedure never reaches the unhandled filter: the kernel's user-callback frame turns it
   into STATUS_FATAL_USER_CALLBACK_EXCEPTION. A vectored handler sees it first, so it is the one place these are caught.
   Only the two codes nothing can recover from are reported: an access violation some outer handler may deal with is not a
   crash. */
static LONG CALLBACK crash_fatal_fault(EXCEPTION_POINTERS* pointers)
{
	switch (pointers->ExceptionRecord->ExceptionCode)
	{
	case EXCEPTION_STACK_OVERFLOW:
	case 0xC000041D: /* STATUS_FATAL_USER_CALLBACK_EXCEPTION */ break;
	default: return EXCEPTION_CONTINUE_SEARCH;
	}
	if (IsDebuggerPresent()) return EXCEPTION_CONTINUE_SEARCH;
	crash_report_and_notify(crash_state, L"hardware fault", pointers);
	return EXCEPTION_CONTINUE_SEARCH;
}

static void crash_on_abort(int signal_number)
{
	(void)signal_number;
	crash_report_and_notify(crash_state, L"abort() called", NULL);
	_exit(3);
}

/* The C runtime's invalid-parameter handler, reached through the fenced shim. */
void iw_crash_on_invalid_parameter(const wchar_t* expression, const wchar_t* function, const wchar_t* file,
                                   uint32_t line, uintptr_t reserved)
{
	(void)reserved;
	wchar_t detail[1024];
	swprintf_s(detail, 1024, L"invalid CRT parameter: %ls in %ls (%ls:%" PRIu32 L")",
	           expression != NULL ? expression : L"?", function != NULL ? function : L"?", file != NULL ? file : L"?",
	           line);
	crash_report_and_notify(crash_state, detail, NULL);
	_exit(3);
}

/* A broken invariant, from iw_trap: the report says what failed and where, and the process ends with status 3. */
static void iw_crash_on_trap(const char* what, const char* file, int line)
{
	wchar_t reason[1024];
	swprintf_s(reason, 1024, L"invariant failed: %hs (%hs:%d)", what != NULL ? what : "?", file != NULL ? file : "?",
	           line);
	if (crash_state != NULL) crash_report_and_notify(crash_state, reason, NULL);
	_exit(3);
}

/* ---- Tracing (IW_TRACE) ------------------------------------------------------------------------------------------------ */

/* Appends one line to the report directory's trace log. Used only when IW_TRACE=1 is set. */
static void crash_trace_line(iw_crash_state* c, const char* text)
{
	char line[IW_CRASH_TRACE_BUFFER];
	const int n = snprintf(line, sizeof line, "%s\r\n", text);
	if (n <= 0) return;
	OutputDebugStringA(line);

	wchar_t path[4096];
	swprintf_s(path, 4096, L"%ls\\%ls-trace.log", c->report_dir, c->app_name);
	const HANDLE file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
	                                NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (!crash_handle_ok(file)) return;
	DWORD written = 0;
	WriteFile(file, line, (DWORD)(n < (int)sizeof line ? n : (int)sizeof line - 1), &written, NULL);
	CloseHandle(file);
}

/* With IW_TRACE_THROW=1, every C++ throw is traced as it happens, which finds an exception an outer catch swallows. */
static LONG CALLBACK crash_trace_throw(EXCEPTION_POINTERS* pointers)
{
	if (pointers->ExceptionRecord->ExceptionCode == 0xE06D7363 && crash_state != NULL && crash_state->reporting == 0)
	{
		void* frames[24];
		memset(frames, 0, sizeof frames);
		const USHORT count = RtlCaptureStackBackTrace(0, 24, frames, NULL);
		char text[IW_CRASH_TRACE_BUFFER];
		snprintf(text, sizeof text, "C++ throw on thread %" PRIu32 ":", (uint32_t)GetCurrentThreadId());
		crash_trace_line(crash_state, text);
		for (USHORT i = 0; i < count; ++i)
		{
			snprintf(text, sizeof text, "    %p", frames[i]);
			crash_trace_line(crash_state, text);
		}
	}
	return EXCEPTION_CONTINUE_SEARCH;
}

/* ---- Installation ------------------------------------------------------------------------------------------------------- */

void iw_crash_install(iw_crash_state* crash, iw_wstring app_name)
{
	if (crash->installed) return;
	crash_state = crash;
	crash->report_file = INVALID_HANDLE_VALUE;

	const size_t name_len = app_name.len < 63 ? app_name.len : 63;
	if (name_len != 0) memcpy(crash->app_name, app_name.p, name_len * sizeof(wchar_t));
	crash->app_name[name_len] = 0;

	crash_resolve_report_dir(crash);
	crash_cache_version(crash);

	/* Loaded and initialised now, not at fault time: the faulting thread may hold the loader lock. */
	LoadLibraryW(L"dbghelp.dll");
	LoadLibraryW(L"dbgcore.dll");
	SymSetOptions(SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_FAIL_CRITICAL_ERRORS |
	              SYMOPT_NO_PROMPTS);
	crash->symbols = SymInitializeW(GetCurrentProcess(), crash->report_dir, TRUE) != FALSE;

	crash->request_event = CreateEventW(NULL, FALSE, FALSE, NULL);
	crash->done_event = CreateEventW(NULL, FALSE, FALSE, NULL);
	crash->report_thread = CreateThread(NULL, IW_CRASH_REPORT_THREAD_STACK, crash_report_thread, crash, 0,
	                                    &crash->report_thread_id);

	wchar_t value[8];
	value[0] = 0;
	crash->trace = GetEnvironmentVariableW(L"IW_TRACE", value, 8) > 0 && value[0] == L'1';
	value[0] = 0;
	crash->trace_throw = GetEnvironmentVariableW(L"IW_TRACE_THROW", value, 8) > 0 && value[0] == L'1';

	SetUnhandledExceptionFilter(crash_unhandled);
	AddVectoredExceptionHandler(0, crash_fatal_fault);
	iw_crash_install_invalid_parameter();
	signal(SIGABRT, crash_on_abort);
	_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
	iw_trap_set_hook(iw_crash_on_trap);

	/* Without this a fault inside a window procedure is swallowed by the kernel's user-callback frame. */
	const HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
	if (kernel32 != NULL)
	{
		typedef BOOL(WINAPI * set_policy_fn)(DWORD);
		const set_policy_fn set_policy = (set_policy_fn)(void*)GetProcAddress(kernel32,
		                                                                      "SetProcessUserModeExceptionPolicy");
		if (set_policy != NULL) set_policy(0);
	}

	if (crash->trace_throw)
	{
		crash->trace = true;
		AddVectoredExceptionHandler(1, crash_trace_throw);
	}

	char text[IW_CRASH_TRACE_BUFFER];
	char utf8[IW_CRASH_UTF8_BUFFER];
	crash_utf8(crash->app_name, utf8, sizeof utf8);
	snprintf(text, sizeof text, "---- %s started, pid %" PRIu32 " ----", utf8, (uint32_t)GetCurrentProcessId());
	if (crash->trace) crash_trace_line(crash, text);
	crash->installed = true;
}
