// ImageWalker by Zac Walker
// Implements ImageWalker 3.0's version check against imagewalker.com.

#include "Updates.h"

#include "Work.h"

#include <libdesktop/core/json.h>
#include <libdesktop/platform/environment.h>
#include <libdesktop/ui/compose.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <format>
#include <memory>

namespace iw::updates
{
	std::optional<Version> parse_version(std::string_view text)
	{
		text = ::core::trim(text);
		if (!text.empty() && (text.front() == 'v' || text.front() == 'V')) text.remove_prefix(1);
		if (text.empty()) return std::nullopt;

		std::array<int, 4> parts{};
		size_t count = 0;
		size_t pos = 0;
		while (pos <= text.size())
		{
			if (count >= parts.size()) return std::nullopt;
			const size_t dot = text.find('.', pos);
			const auto segment = dot == std::string_view::npos ? text.substr(pos) : text.substr(pos, dot - pos);
			if (segment.empty()) return std::nullopt;
			for (const char ch : segment)
				if (ch < '0' || ch > '9') return std::nullopt;

			int value = 0;
			const auto [ptr, ec] = std::from_chars(segment.data(), segment.data() + segment.size(), value);
			if (ec != std::errc{} || ptr != segment.data() + segment.size() || value < 0) return std::nullopt;
			parts[count++] = value;

			if (dot == std::string_view::npos) break;
			pos = dot + 1;
		}
		return Version{parts[0], parts[1], parts[2], parts[3]};
	}

	bool is_newer_version(const std::string_view available, const std::string_view current)
	{
		const auto offered = parse_version(available);
		const auto installed = parse_version(current);
		return offered && installed && *offered > *installed;
	}

	::platform::web_request build_version_request(const std::string_view version, const std::string_view osName,
	                                              const std::optional<bool> firstRunEver,
	                                              const std::optional<uint64_t> packedEnvironment)
	{
		::platform::web_request req;
		req.path = "/ver";
		req.query.emplace_back("v", std::string(version));
		if (firstRunEver) req.query.emplace_back("f", *firstRunEver ? "1" : "0");
		if (!osName.empty()) req.query.emplace_back("os", std::string(osName));
		if (packedEnvironment) req.query.emplace_back("s", ::core::to_hex(*packedEnvironment));
		return req;
	}

	CheckResult parse_version_response(const int statusCode, const std::string_view body,
	                                   const std::string_view currentVersion)
	{
		CheckResult result;
		if (statusCode != 200 || body.empty()) return result;

		::core::json::json_doc json;
		json.Parse(body.data(), body.size());
		if (json.HasParseError() || !json.IsObject()) return result;

		const auto version = ::core::json::safe_string(json, "current_version");
		if (!parse_version(version)) return result;

		result.ok = true;
		result.currentVersion = version;
		result.updateAvailable = is_newer_version(version, currentVersion);
		return result;
	}

	CheckResult check_online(const std::string_view currentVersion, const std::optional<bool> firstRunEver,
	                         const bool includeEnvironment)
	{
		const std::optional<uint64_t> packed = includeEnvironment
		                                           ? std::optional<uint64_t>(
														 ::platform::pack_environment(::platform::environment()))
		                                           : std::nullopt;
		const auto req = build_version_request(currentVersion, ::platform::OS(), firstRunEver, packed);
		const auto connection = ::platform::connect_to_host(host);
		if (!connection) return {};
		const auto response = ::platform::send_request(connection, req);
		return parse_version_response(response.status_code, response.body, currentVersion);
	}

	bool can_install_updates()
	{
		return ::platform::environment().family == ::platform::os_family::windows;
	}

	std::string_view setup_file_name(const ::platform::machine_arch machine)
	{
		return machine == ::platform::machine_arch::x86 ? "imagewalker-3.0-setup-x86.exe" : "imagewalker-3.0-setup.exe";
	}

	std::string update_tooltip(const std::string_view availableVersion, const std::string_view currentVersion)
	{
		return std::format("Update available\nVersion {} of ImageWalker is available.\n"
		                   "You are currently using version {}.",
		                   availableVersion, currentVersion);
	}

	bool run_busy_dialog(::ui::frame& parent, const icon_index glyph, const std::string_view title,
	                     const std::string_view message, std::function<void()> work)
	{
		if (!work) return false;

		class BusyDialogHost final : public ::ui::frame_host
		{
		public:
			BusyDialogHost(const icon_index glyph, const std::string_view title, const std::string_view message)
			{
				::ui::button* cancelButton = nullptr;
				auto header = ::ui::row({.align = ::ui::flex_align::center, .gap = 10}, ::ui::icon(glyph),
				                        ::ui::heading(title));
				header->flex.shrink = 0;

				auto body = ::ui::text(message);
				body->flex.shrink = 0;

				auto bar = ::ui::progress(std::nullopt);
				bar->flex.shrink = 0;

				auto actions = ::ui::row({.justify = ::ui::flex_justify::end, .align = ::ui::flex_align::center},
				                         ::ui::bind(cancelButton, ::ui::push_button("Cancel", [this]
				{
					if (dialog) dialog->close(true);
				})));
				actions->flex.shrink = 0;
				if (cancelButton)
				{
					cancelButton->room = {24, 0};
					cancel = cancelButton;
				}

				root = ::ui::column({.gap = 12, .padding = 20}, std::move(header), std::move(body), std::move(bar),
				                    std::move(actions));
			}

			int fitted_height(const int width) const
			{
				auto* const mc = cancel ? cancel->metrics() : nullptr;
				return mc && root ? root->measure(*mc, width).cy : 0;
			}

			void on_window_layout(render::measure_context& mc, const core::sizei extent, const bool minimized) override
			{
				if (root && !minimized) root->layout(mc, core::recti(extent));
			}

			void on_window_paint(render::draw_context& dc) override
			{
				if (root) root->render(dc, {});
			}

			bool is_caption_area(const core::pointi loc) const override
			{
				return root && loc.y < root->bounds.top + 48;
			}

			void visit_elements(core::function_ref<void(::ui::element&, core::pointi)> visit) override
			{
				if (root) visit(*root, {});
			}

			::ui::dialog_frame_ptr dialog;
			::ui::elements_ptr root;
			::ui::button* cancel{};
		};

		BusyDialogHost dialogHost(glyph, title, message);
		dialogHost.dialog = parent.create_dlg(dialogHost);
		if (!dialogHost.dialog) return false;

		auto& dlg = *dialogHost.dialog;
		dlg.title(title);

		const auto scale = dlg.scale_factor() * render::base_font_size() /
		                   static_cast<double>(render::default_font_size);
		core::sizei size{::core::round(420 * scale), 0};
		const auto over = parent.window_bounds();
		const auto workArea = over.is_empty() ? ::platform::desktop_bounds(true) : ::platform::monitor_work_area(over);
		if (!workArea.is_empty()) size.cx = (std::min)(size.cx, workArea.width() * 9 / 10);

		dlg.layout();
		size.cy = (std::max)(::core::round(150 * scale), dialogHost.fitted_height(size.cx));
		auto bounds = core::recti(size);
		if (!workArea.is_empty())
		{
			size.cy = (std::min)(size.cy, workArea.height() * 9 / 10);
			bounds = ::core::center_rect(size, over.is_empty() ? workArea : over);
			bounds = bounds.offset(std::clamp(bounds.left, workArea.left,
			                                  (std::max)(workArea.left, workArea.right - size.cx)) -
			                           bounds.left,
			                       std::clamp(bounds.top, workArea.top,
			                                  (std::max)(workArea.top, workArea.bottom - size.cy)) -
			                           bounds.top);
		}

		parent.enable(false);
		const auto parentId = parent.id();
		const ::core::scope_exit restore([&]
		{
			if (auto* const behind = ::ui::find_frame(parentId)) behind->enable(true);
			dlg.destroy();
			dialogHost.dialog.reset();
		});

		dlg.position(bounds);
		if (dialogHost.cancel) dialogHost.cancel->focus();

		::platform::ui_scope scope;
		bool finished = false;
		auto done = scope.guard([&dlg, &finished]
		{
			finished = true;
			dlg.close(false);
		});

		if (!work::queue(work::Queue::web, [work = std::move(work), done]() mutable
		{
			try
			{
				work();
			}
			catch (...)
			{
			}
			::platform::run_ui([done]() mutable { done(); });
		}))
		{
			return false;
		}

		return dlg.wait_for_close() == ::ui::close_result::ok && finished;
	}
}
