// ImageWalker by Zac Walker
// What ImageWalker 3.0 tells a crash report of its run, and where its reports go: libdesktop writes a report when the
// process crashes, and sends the ones earlier runs left (libdesktop/platform/crash_send.h).

#pragma once

#include <libdesktop/platform.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace iw::crash_reports
{
	// diffractor.com, which takes the reports of all Zac Walker's applications, under "ImageWalker CRASH report".
	::platform::crash_report_destination destination();

	// The lines a report starts with: the release, whether the run sends reports, and the system it ran on.
	std::string text(bool reports);

	// The bytes as raw deflate (RFC 1951), as a zip's file holds them, or nothing where zlib could not.
	std::optional<std::vector<uint8_t>> deflate_raw(std::span<const uint8_t> data);
}
