// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Test entry point, split from the startup in Main.cpp. Runs self-tests in console mode instead of opening a
// window, or runs an isolated case before platform startup. Asked for an agent's
// session (-mcp, -tool:), it serves one as the application does, reporting a fault's stack on stderr.

#include "app.h"
#include "dd_test.h"
#include "test_runner.h"

#include "libdesktop/platform/app.h"

#include <string.h>

int main(int argc, char** argv)
{
	/* A failed check or a fault reports its stack on stderr, in a test run and in an agent's session alike (dd_test.h);
	   a dump goes beside the program. */
	dd_test_crash_install(NULL);
	static const char isolated[] = "test-isolated";
	for (int i = 1; i < argc; ++i)
	{
		const char* arg = argv[i];
		if (arg[0] == '-' || arg[0] == '/')
		{
			arg += arg[0] == '-' && arg[1] == '-' ? 2 : 1;
			if (strncmp(arg, isolated, sizeof isolated - 1) == 0)
			{
				return iw3_test_run_isolated(argc == 2 && arg[sizeof isolated - 1] == ':' ? arg + sizeof isolated : "");
			}
		}
	}
	pf_config config;
	pf_app app;
	iw3_app_config(&config, &app, iw3_test_run);
	return pf_run(&config, &app);
}

/* The crash handlers, which need the system's headers. */
#define DD_TEST_MAIN 1
#include "dd_test.h"
