// ImageWalker by Zac Walker
// Checks imagewalker.com for newer ImageWalker 3.0 releases: version comparison, /ver request construction,
// response parsing, and whether this system supports running the downloaded Windows setup.

#pragma once

#include "Icons.h"

#include <libdesktop/platform.h>
#include <libdesktop/ui.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace iw::updates
{
	inline constexpr std::string_view host = "imagewalker.com";
	inline constexpr std::string_view downloadsUrl = "https://imagewalker.com/#downloads";
	inline constexpr std::string_view expectedSigner = "Zachariah Walker";

	// The setup an update fetches from imagewalker.com: the 32-bit build's on 32-bit Windows, the 64-bit build's on any
	// other. Each installs on its own Windows alone (Setup/ImageWalker.nsi), and tools/package-release.ps1 makes both.
	std::string_view setup_file_name(::platform::machine_arch machine);

	struct Version
	{
		int major = 0;
		int minor = 0;
		int patch = 0;
		int build = 0;

		friend auto operator<=>(const Version&, const Version&) = default;
	};

	struct CheckResult
	{
		bool ok{};
		std::string currentVersion;
		bool updateAvailable{};
	};

	// Parses 1 to 4 dot-separated non-negative version numbers, tolerating a leading 'v' and surrounding whitespace.
	std::optional<Version> parse_version(std::string_view text);
	bool is_newer_version(std::string_view available, std::string_view current);

	// Builds the GET /ver request carrying version and OS details, plus first-run and packed platform identity on
	// daily checks. No feature-usage flags are sent.
	::platform::web_request build_version_request(std::string_view version, std::string_view osName,
	                                              std::optional<bool> firstRunEver = std::nullopt,
	                                              std::optional<uint64_t> packedEnvironment = std::nullopt);

	// Interprets the /ver HTTP response body without touching the network.
	CheckResult parse_version_response(int statusCode, std::string_view body, std::string_view currentVersion);

	// Queries imagewalker.com/ver synchronously; call from a background worker, never the UI thread.
	CheckResult check_online(std::string_view currentVersion, std::optional<bool> firstRunEver = std::nullopt,
	                         bool includeEnvironment = false);

	// True where ImageWalker ships a signed interactive setup that platform::install can launch.
	bool can_install_updates();

	// Tooltip shown when pointing at the title bar's new-version lightbulb button.
	std::string update_tooltip(std::string_view availableVersion, std::string_view currentVersion);

	// Runs background work on the web queue behind a centered modal progress dialog over parent, blocking input to
	// parent until the work finishes or the user presses Cancel / Escape. Returns true if the work completed before
	// the dialog was cancelled, false if cancelled or no dialog could be created.
	bool run_busy_dialog(::ui::frame& parent, icon_index glyph, std::string_view title, std::string_view message,
	                     std::function<void()> work);
}
