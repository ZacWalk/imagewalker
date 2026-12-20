// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: Build-variant flags for Linux package builds whose updates come from the package manager.

#include "app_version.h"

bool iw3_package_updates(void)
{
	return true;
}

bool iw3_store_build(void)
{
	return false;
}
