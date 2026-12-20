// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Application entry point (Main.cpp). Kept apart from app.c so tests/iw30/test_main.c can link the
// application with a main of its own.

#include "app.h"

#include "libdesktop/platform/app.h"

int main(void)
{
	pf_config config;
	pf_app app;
	iw3_app_config(&config, &app, NULL);
	return pf_run(&config, &app);
}
