/* ImageWalker 2.0, 2.2 and 2.3 in C: the in-app test harness, run by /test.

   The legacy IW_TEST macro defined a function and registered it at start-up. dd's docs/c.md forbids macros that
   generate code, so each test module lists its cases in a static table, and a suite is an object that names one table.
   The apps run the suites that the build's registry lists (iw2x_test_suites, below). The output is the legacy's, line
   for line: the banner "<release name> tests", one line per case ("ok" or "FAILED") with each false check before it,
   and the summary "N of M passed, C checks, A assertion failures". The exit code is the number of failing cases, or 1
   when no case ran.

   A case that needs files makes them in a folder of the run's own, which the runner removes after its last case and a
   later run removes if the run was killed (the AGENTS.md rule for test files). */

#ifndef IW_TEST_H
#define IW_TEST_H

#include "iw_base.h"
#include "iw_sys.h"
#include "iw_text.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

typedef struct iw_check_ctx
{
	const char* case_name; /* the case being run; a fault in it is reported against this name */
	uint32_t checks;       /* IW_TEST_CHECK evaluations in this case */
	uint32_t failures;     /* the checks that were false */
} iw_check_ctx;

/* Records a false condition and carries on, so every failure in a case is reported, as the legacy IW_CHECK did. */
#define IW_TEST_CHECK(ctx, condition)                                                                                  \
	((ctx)->checks++, (condition) ? (void)0 : iw_test_fail((ctx), #condition, __FILE__, __LINE__))

/* IW_TEST_CHECK for two values that must be equal. The report shows both expressions. */
#define IW_TEST_CHECK_EQ(ctx, a, b)                                                                                    \
	((ctx)->checks++, ((a) == (b)) ? (void)0 : iw_test_fail((ctx), #a " == " #b, __FILE__, __LINE__))

/* Prints "FAIL file(line): expression" at once, as the legacy did, and counts the failure. */
void iw_test_fail(iw_check_ctx* ctx, const char* expression, const char* file, int line);

typedef void (*iw_test_fn)(iw_check_ctx* ctx);

typedef struct iw_test_case
{
	const char* name; /* the legacy case name, kept verbatim so the output reads the same */
	iw_test_fn fn;
} iw_test_case;

typedef struct iw_test_suite
{
	const char* name; /* the area: "imaging", "folder", ... */
	const iw_test_case* cases;
	size_t count;
} iw_test_suite;

/* A suite object over a static case table: const iw_test_suite iw2x_wp4_imaging = IW_TEST_SUITE("imaging", cases). */
#define IW_TEST_SUITE(suite_name, table) {suite_name, table, sizeof(table) / sizeof((table)[0])}

/* Runs every case of every suite, in the order given, and prints the report to stdout. Returns the number of failing
   cases. */
int iw_test_run(const iw_test_suite* const* suites, size_t suite_count, iw_wstring release_name);

/* The in-app suites of a build, in package order. CMake writes them into iw2x_test_registry.c from the packages' tests
   files (tests/iw2x/wpN.cmake), and each release's executable links them; /test runs them. */
extern const iw_test_suite* const iw2x_test_suites[];
extern const size_t iw2x_test_suite_count;

/* Whether the command line asks for the in-app tests: /test or -test as its own token, outside quotes. The start-up
   reads it before anything else, and iw_args_parse agrees with it. */
bool iw_test_requested(iw_wstring command_line);

/* A folder for a case's files, under %TEMP% and owned by the run. The text lives until iw_test_run returns. */
iw_status iw_test_temp_folder(iw_wstring* folder);

/* Window placement for native windows a case creates: the test's windows are kept off the desktop and refused
   activation (the legacy OffscreenWindows policy). A window that needs its real geometry, such as a full-screen check,
   is kept with iw_test_preserve_geometry, and iw_test_outside_desktop says whether a window lies beyond the desktop. */
bool iw_test_preserve_geometry(HWND window);
bool iw_test_outside_desktop(HWND window);

#ifdef __cplusplus
}
#endif

#endif
