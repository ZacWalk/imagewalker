// ImageWalker by Zac Walker
// Starts ImageWalker 3.0 through libdesktop's application lifecycle: its window, its self-tests, the timed screenshot,
// or an agent session over MCP.

#include "Agent.h"
#include "CrashReports.h"
#include "DesktopServices.h"
#include "DiagnosticLog.h"
#include "Icons.h"
#include "MainWindow.h"
#include "MediaDecode.h"
#include "Screenshot.h"
#include "Settings.h"
#include "Tests.h"
#include "Theme.h"
#include "Undo.h"
#include "Work.h"

#include <iw/imaging/Diagnostics.h>

#include <cctype>
#include <filesystem>
#include <optional>
#include <string>
#include <thread>

namespace
{
	// Where '/' separates the folders of a path, an argument it starts is a path, and switches take '-' alone.
	constexpr bool slashSwitches = std::filesystem::path::preferred_separator != '/';

	bool is_switch(const std::string_view argument)
	{
		return !argument.empty() && (argument.front() == '-' || (slashSwitches && argument.front() == '/'));
	}

	bool switch_is(std::string_view value, const std::string_view name)
	{
		while (value.size() > 1 && is_switch(value)) value.remove_prefix(1);
		if (value.size() != name.size()) return false;
		for (size_t i = 0; i < value.size(); ++i)
			if (std::tolower(static_cast<unsigned char>(value[i])) != std::tolower(static_cast<unsigned char>(name[i])))
				return false;
		return true;
	}

	// The folder -profile:<folder> names, empty where it names none; nothing for any other argument.
	std::optional<std::string> profile_of(std::string_view argument)
	{
		constexpr std::string_view name = "profile";
		if (!is_switch(argument)) return std::nullopt;
		while (argument.size() > 1 && is_switch(argument)) argument.remove_prefix(1);
		if (switch_is(argument, name)) return std::string{};
		if (argument.size() <= name.size() || !switch_is(argument.substr(0, name.size()), name) ||
		    (argument[name.size()] != ':' && argument[name.size()] != '='))
			return std::nullopt;
		return std::string(argument.substr(name.size() + 1));
	}
}

namespace iw
{
	class ImageWalkerApp final : public ::ui::app
	{
	public:
		int result(const int code) const { return capture_.result(code); }

		explicit ImageWalkerApp(const capture::Request& screenshot) :
			initialPath_(screenshot.input), capture_(screenshot), screenshotMode_(screenshot.enabled)
		{
		}

		bool pre_init() override
		{
			imaging::set_diagnostic_sink([](const std::wstring_view message) { diagnostics::write(message); });
			media::install_ffmpeg_log();
			icons::install();
			return true;
		}

		bool parse_command_line(const std::string_view commandLine) override
		{
			const auto arguments = ::platform::command_line_arguments();
			for (size_t index = 1; index < arguments.size() && !screenshotMode_; ++index)
			{
				const auto& argument = arguments[index];
				if (switch_is(argument, "test")) runTests_ = true;
				else if (switch_is(argument, "test-no-clipboard"))
				{
					runTests_ = true;
					skipClipboardTests_ = true;
				}
				else if (const auto profile = profile_of(argument))
				{
					if (profile->empty())
					{
						// No window opens: the run ends at once, as a console run does, with the reason on stderr.
						std::fputs("ImageWalker: -profile names a folder: -profile:<folder>.\n", stderr);
						commandLineRefused_ = true;
						return true;
					}
					profile_ = desktop::path_from_utf8(*profile);
					std::error_code error;
					if (auto full = std::filesystem::absolute(profile_, error); !error) profile_ = std::move(full);
				}
				else if (initialPath_.empty() && !argument.empty() && !is_switch(argument))
					initialPath_ = desktop::path_from_utf8(argument);
			}
			// The settings beside the executable, or a profile's apart from the user's.
			::platform::use_settings_folder(profile_.empty() ? settings::folder() : desktop::folder_path(profile_));
			// An agent's session, or one of its tools called from the command line, which the console answers.
			host_ = ::ui::agent_host::from_command_line(agent_, commandLine);
			// What a crash report says of this run, in case it is the one a crash ends. A self-test, a profile of its
			// own or a screenshot reports nothing - its crashes are the developer's to see, and a profile's settings
			// are not the user's to decide the user's reports by - nor does a session that may not reach the network.
			reportsCrashes_ = !runTests_ && profile_.empty() && !screenshotMode_ &&
			                  (!host_ || host_->options().allow.network);
			::platform::set_crash_report_text(crash_reports::text(reportsCrashes_));
			if (host_)
			{
				// stdout is the protocol's, or the tool's answer's, alone.
				diagnostics::console_to_stderr(true);
				agent_.profile(profile_);
				agent_.add_tools(*host_);
				if (host_->is_console()) return true;
			}
			return runTests_ && !host_;
		}

		int run_console_mode() override
		{
			if (commandLineRefused_) return 2;
			if (host_ && host_->is_console()) return host_->run_tool_once();
			int result = 1;
			// The suite runs on a worker of its own, as the window's work does, readied for libdesktop.
			std::thread tests([this, &result]
			{
				const ::platform::thread_init init(::platform::thread_purpose::worker);
				result = tests::run_all(skipClipboardTests_);
			});
			tests.join();
			work::shutdown();
			return result;
		}

		::core::mcp::server_ptr agent_server() override { return ::ui::agent_server(host_); }

		bool load_settings(const ::platform::setting_file_ptr&) override { return true; }

		bool can_exit() override { return !mainWindow_ || mainWindow_->can_exit(); }

		bool init(std::string_view) override
		{
			theme::apply(static_cast<theme::Appearance>(
				std::clamp(::platform::settings()->get("ImageWalker30", "Appearance", 0), 0, 2)));

			// Undo records what the window changes; a session that may not change files has nothing to record.
			// Background update checks reach imagewalker.com only when the session allows network access and we are
			// not capturing a deterministic screenshot.
			const bool allowNetwork = !screenshotMode_ && (!host_ || host_->options().allow.network);
			if (!host_ || host_->options().allow.write)
			{
				undo::initialize_live_history(profile_);
				mainWindow_ = std::make_unique<MainWindow>(&undo::history(), allowNetwork, reportsCrashes_);
			}
			else mainWindow_ = std::make_unique<MainWindow>(nullptr, allowNetwork, reportsCrashes_);

			// A session's window is out of sight unless the session asks to see it.
			const bool hidden = host_ && host_->options().presence != ::ui::agent_presence::visible;
			::ui::frame_style style;
			style.drawn_caption = true;
			style.client_size = {1280, 800};
			style.minimum_client = {640, 480};
			style.resizable = true;
			style.can_drop = !host_;
			style.hardware_accelerated = wants_gpu();
			style.offscreen = hidden;
			style.no_focus = hidden;
			style.colors = theme::frame_colors();
			// The window keeps its frame, which draws it; the application outlives both.
			auto frame = ::ui::create_app_frame(*this, ::platform::settings(), *mainWindow_, style);
			if (!frame || !mainWindow_->attach(std::move(frame), initialPath_))
			{
				diagnostics::write(L"ImageWalker 3.0 could not create its main window.\n");
				mainWindow_.reset();
				return false;
			}
			auto& window = mainWindow_->frame();
			window.show(true);
			// From here on the session's tiers hold however a command is reached: a key, a button, a menu row.
			if (host_) host_->started();
			if (!capture_.start(window))
			{
				capture::report(L"could not start the capture timer.");
				return false;
			}
			return true;
		}

		bool wants_gpu() const override { return !host_ || host_->options().presence == ::ui::agent_presence::visible; }

		void system_event(const ::platform::os_event_type event) override
		{
			if (!mainWindow_) return;
			if (event == ::platform::os_event_type::graphics_device_lost) mainWindow_->release_graphics();
			if (event == ::platform::os_event_type::options_changed)
			{
				// Following the system, the window changes with it.
				theme::apply(theme::choice());
				mainWindow_->appearance_changed();
			}
		}

		bool key_down(const ::platform::key key, const ::platform::key_state keys) override
		{
			return mainWindow_ && mainWindow_->key(key, keys);
		}

		bool text_input(std::string_view) override { return false; }

		::ui::focus_mode focus_mode() const override { return ::ui::focus_mode::view; }

		void track_menu(::ui::frame& parent, const core::recti bounds,
		                const std::vector<::ui::command_ptr>& commands) override
		{
			parent.track_menu(bounds, commands);
		}

		void final_exit() override
		{
			mainWindow_.reset();
			work::shutdown();
		}

	private:
		// The application's window: made in init, and let go of in final_exit.
		std::unique_ptr<MainWindow> mainWindow_;
		// Declared after the window it reads through, and before the host, which answers through it, so it outlives
		// the host and the window outlives it.
		Agent agent_{mainWindow_};
		::ui::agent_host_ptr host_;
		std::filesystem::path profile_;
		std::filesystem::path initialPath_;
		capture::Timer capture_;
		bool screenshotMode_{};
		bool runTests_{};
		bool skipClipboardTests_{};
		bool commandLineRefused_{};
		bool reportsCrashes_{};
	};
}

int main(int argc, char* argv[])
{
	// The settings file and the log are named after the application; a debug build keeps its own beside a release
	// build's, as its executable's d suffix does.
#ifdef NDEBUG
	::core::set_app_name("imagewalker30");
#else
	::core::set_app_name("imagewalker30d");
#endif
	const auto screenshot = iw::capture::command_line();
	if (screenshot.enabled && screenshot.output.empty())
	{
		iw::capture::report_usage();
		return 2;
	}
	iw::ImageWalkerApp app(screenshot);
	return app.result(::platform::run(app, argc, argv));
}
