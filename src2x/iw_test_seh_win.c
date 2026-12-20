/* The one fenced file of the test harness. A structured exception is an MSVC extension, so it stays here: a case that
   faults is reported as a failure by iw_test.c, and the run goes on with the next case. */

#include "iw_test.h"

#include <windows.h>

bool iw_test_call_guarded(iw_test_fn fn, iw_check_ctx* ctx)
{
	__try
	{
		fn(ctx);
		return true;
	}
	__except (EXCEPTION_EXECUTE_HANDLER)
	{
		return false;
	}
}
