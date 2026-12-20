/* The fenced part of the crash reporter (iw_sys_crash.c). It holds what the C language and the C runtime's interfaces
   need that a plain C file cannot say: a structured exception guard, which is an MSVC extension, and the invalid-parameter
   handler, whose signature the C runtime fixes with its own spelling of an unsigned int. The reporter's logic is in
   iw_sys_crash.c. */

#include <windows.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

void iw_crash_on_invalid_parameter(const wchar_t* expression, const wchar_t* function, const wchar_t* file,
                                   uint32_t line, uintptr_t reserved);

/* Runs fn(ctx) under a structured exception guard. Returns false, with the exception's code, when it faulted. */
bool iw_crash_guarded(void (*fn)(void* ctx), void* ctx, DWORD* code)
{
	__try
	{
		fn(ctx);
		return true;
	}
	__except (EXCEPTION_EXECUTE_HANDLER)
	{
		*code = GetExceptionCode();
		return false;
	}
}

static void iw_crash_invalid_parameter(const wchar_t* expression, const wchar_t* function, const wchar_t* file,
                                       unsigned int line, uintptr_t reserved)
{
	iw_crash_on_invalid_parameter(expression, function, file, (uint32_t)line, reserved);
}

void iw_crash_install_invalid_parameter(void)
{
	_set_invalid_parameter_handler(iw_crash_invalid_parameter);
}
