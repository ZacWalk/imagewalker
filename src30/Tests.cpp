// ImageWalker by Zac Walker
// Implements ImageWalker 3.0 backend, workflow and native-platform regression tests.

#include "TestSystem.h"
#include "Tests.h"

#include <iw/imaging/Color.h>
#include "Agent.h"
#include "AppLayout.h"
#include "CollectionState.h"
#include "Dpi.h"
#include "Format.h"
#include "NavigationHistory.h"
#include "Paths.h"
#include "PixelOps.h"
#include "SelectionModel.h"
#include "Files.h"
#include "ControlPanel.h"
#include "ImageEdits.h"
#include "ImageResampler.h"
#include "LoadingModel.h"
#include "TaskConvert.h"
#include "TaskEdit.h"
#include "TaskModel.h"
#include "TaskRename.h"
#include "TaskRunner.h"
#include "Tools.h"
#include "ZoomModel.h"
#include "DesktopServices.h"
#include "Help.h"
#include "Settings.h"
#include "TestUi.h"
#include "Theme.h"
#include "DiagnosticLog.h"
#include "Updates.h"
#include "CrashReports.h"
#include "Work.h"
#include "TestPhotoGeometry.h"
#include "UndoTests.h"
#include "MediaTests.h"
#include "RetroTests.h"
#include "FolderTreeTests.h"
#include "PhotoOrientationTests.h"
#include "SelectionStack.h"

#include <array>
#include <filesystem>
#include <atomic>
#include <cmath>
#include <cstring>
#include <format>
#include <fstream>
#include <optional>
#include <set>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#include <zlib.h>

namespace iw::tests
{
	namespace
	{
		void emit(const std::wstring& text)
		{
			diagnostics::write(text);
		}

		class Reporter
		{
		public:
			void section(const wchar_t* name) { emit(std::format(L"[ RUN  ] {}\n", name)); }

			void check(const bool condition, const wchar_t* message)
			{
				++total_;
				if (condition) return;
				++failures_;
				emit(std::format(L"  FAIL: {}\n", message));
			}

			int failures() const { return failures_; }
			int total() const { return total_; }

		private:
			int failures_{};
			int total_{};
		};

		ui::Element make_item(const int id, const app::recti bounds)
		{
			ui::Element element;
			element.id = id;
			element.bounds = bounds;
			return element;
		}

		bool rect_equals(const app::recti a, const app::recti b)
		{
			return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
		}

		void skip(const std::wstring_view what)
		{
			emit(std::format(L"[ SKIP ] {}\n", what));
		}

		using system_fixtures::file_identities_known;
		using system_fixtures::skip_without_identities;

		void test_mode_bar(Reporter& reporter)
		{
			reporter.section(L"ModeBar input, toggles, overflow and layout");
			// The bar in its pane in a headless window, which places the pane and keeps what the bar draws again.
			TestApp application;
			PaneWindowHost holder;
			const auto window = ::ui::test::make_headless_window(application, holder, {42, 354});
			auto& bar = holder.place(std::make_unique<ModeBarPane>(ModeBar::pane_style()), {0, 0, 42, 354}).host();
			window->layout();
			auto& record = ::ui::test::record(*window);
			bar.set_modes({
				{1, ModeBar::Glyph::browse, L"Browse", {}, true},
				{2, ModeBar::Glyph::folders, L"Folders", {}, true},
				{3,
			     ModeBar::Glyph::convert,
			     L"Convert",
			     {},
			     false,
			     true,
			     false,
			     L"Convert or resize",
			     L"Select photos to convert"},
				{4, ModeBar::Glyph::rename, L"Rename"},
				{5, ModeBar::Glyph::fullscreen, L"Full", {}, true},
			});
			bar.set_shortcuts({
				{100, ModeBar::Glyph::folder, L"First", L"first", false, true, true, L"First", L"C:\\first"},
				{101, ModeBar::Glyph::pictures, L"Pictures"},
				{102, ModeBar::Glyph::folder, L"Overflowed", L"overflowed", false, true, true},
			});
			bar.set_footer({
				{200,
			     ModeBar::Glyph::folder,
			     L"DisabledFooter",
			     {},
			     false,
			     false,
			     false,
			     L"DisabledFooter",
			     L"Not available"},
				{201, ModeBar::Glyph::folder, L"ActiveFooter"},
			});
			std::vector<ModeBar::Button> commands;
			std::vector<int> removed;
			std::vector<std::string> hoveredTooltips;
			bar.set_command_handler([&commands](const auto& button) { commands.push_back(button); });
			bar.set_remove_handler([&removed](const auto& button) { removed.push_back(button.id); });
			bar.set_hover_handler([&hoveredTooltips](const ::ui::command_ptr& command, core::recti)
			{ hoveredTooltips.push_back(command ? command->tooltip_text : std::string{}); });
			bar.set_checked(3);
			const auto center = [](const app::recti rect)
			{
				return core::pointi{rect.x + rect.width / 2, rect.y + rect.height / 2};
			};
			const auto click = [&bar](const core::pointi point)
			{
				bar.on_pointer_down({.loc = point});
			};
			for (const auto& rect : bar.mode_bounds()) click(center(rect));
			reporter.check(commands.size() == 5 && !commands[0].checked && commands[1].checked && commands[2].checked &&
			                   !commands[3].checked && commands[4].checked,
			               L"checking a mode clears other modes but retains Folders and Full toggles");
			commands.clear();
			bar.set_enabled(3, false);
			const auto disabledCenter = center(bar.mode_bounds()[2]);
			click(disabledCenter);
			bar.on_double_click({.loc = disabledCenter});
			click({23, 1});
			click({23, 400});
			reporter.check(commands.empty(), L"disabled buttons and margins never dispatch");
			// Footer buttons anchor at the bottom and dispatch enabled items only.
			reporter.check(bar.footer_bounds().size() == 2 &&
			                   bar.footer_bounds()[0].y > bar.mode_bounds().back().bottom(),
			               L"footer buttons anchor at the bottom of the bar");
			click(center(bar.footer_bounds()[0]));
			click(center(bar.footer_bounds()[1]));
			reporter.check(commands.size() == 1 && commands.front().id == 201,
			               L"enabled footer buttons dispatch while disabled ones do not");
			commands.clear();
			// Overflow menu collects shortcuts that do not fit above the footer.
			reporter.check(bar.has_overflow() && bar.shortcut_bounds().size() == 1 && bar.overflow_menu().size() == 2,
			               L"shortcuts that do not fit above the footer move into the overflow menu");
			for (const auto point :
			     {app::pointi(center(bar.shortcut_bounds()[0]).x, center(bar.shortcut_bounds()[0]).y),
			      app::pointi(center(bar.mode_bounds()[0]).x, center(bar.mode_bounds()[0]).y)})
				for (const auto& command : bar.context_menu(point))
					if (command && command->invoke) command->invoke();
			reporter.check(removed == std::vector<int>{100}, L"only removable shortcuts offer their removal");
			// The pointer as the window gives it, over the bar's pane.
			const auto pointer = [&window](const ::platform::pointer_action action, const core::pointi point)
			{
				::ui::post_pointer(*window, action, ::platform::pointer_button::left, point);
			};
			const auto firstCenter = center(bar.mode_bounds()[0]);
			hoveredTooltips.clear();
			pointer(::platform::pointer_action::move, firstCenter);
			record.invalidated.clear();
			pointer(::platform::pointer_action::move, {firstCenter.x + 1, firstCenter.y + 1});
			reporter.check(record.invalidated.empty(), L"moving inside the same button does not repaint");
			pointer(::platform::pointer_action::move, disabledCenter);
			pointer(::platform::pointer_action::leave, {});
			const auto left = record.invalidated.size();
			pointer(::platform::pointer_action::move, firstCenter);
			const auto whole = [](const core::recti area)
			{
				return area == core::recti{0, 0, 42, 354};
			};
			reporter.check(left == 1 && record.invalidated.size() == 2 &&
			                   std::ranges::all_of(record.invalidated, whole),
			               L"leaving clears hover and reentry repaints, the bar's pane alone");
			reporter.check(hoveredTooltips.size() >= 3 && hoveredTooltips[0] == "Browse" &&
			                   hoveredTooltips[1] == "Convert or resize" && hoveredTooltips[2].empty(),
			               L"hovering buttons (including disabled ones) reports their tooltip and leaving clears it");

			// A window at 200 percent lays the bar out at twice the size, measured at twice the scale, which a headless
			// window's scale of 1 never asks for.
			::ui::test::fake_measure_context doubled;
			doubled.scale_factor = 2.0;
			bar.on_window_layout(doubled, {84, 708}, false);
			reporter.check(bar.width() == 84, L"the icon-only strip width scales with its pane at 200 percent");
			click(center(bar.mode_bounds()[0]));
			reporter.check(commands.size() == 1 && commands.front().id == 1, L"hit testing uses the scaled layout");
			bar.set_dpi(0);
			reporter.check(bar.width() == 42, L"an unspecified DPI uses 96");
			::ui::test::fake_measure_context wideFont({.char_width = 12, .char_height = 16});
			bar.measure(wideFont);
			reporter.check(bar.width() == 42, L"an icon-only bar stays narrow regardless of caption font width");

			bool stableArgument = false;
			bar.set_command_handler([&](const ModeBar::Button& button)
			{
				bar.set_modes({{99, ModeBar::Glyph::convert, L"Replacement"}});
				stableArgument = button.id == 1 && button.caption == L"Browse";
			});
			click(center(bar.mode_bounds()[0]));
			reporter.check(stableArgument,
			               L"a callback can rebuild the modes without invalidating its selected button");
		}

		class HostedTestTask final : public TaskView
		{
		public:
			HostedTestTask(::ui::pane& pane, ::platform::executor executor) : TaskView(pane, std::move(executor)) {}
			std::wstring title() const override { return L"Host integration"; }
			bool confirmClose{};
			bool undoAvailable{};
			int undoCount{};
			int prompts{};
			bool can_undo_draft() const override { return undoAvailable; }
			bool undo_draft() override
			{
				if (!undoAvailable) return false;
				++undoCount;
				undoAvailable = false;
				return true;
			}
			void publish_status(std::wstring text) { set_status(std::move(text)); }
		protected:
			void build_controls() override {}
			std::vector<Column> review_columns() const override { return {{L"Source"}}; }
			bool auto_analyze() const override { return false; }
			bool confirm_cancel_close() override
			{
				++prompts;
				return confirmClose;
			}
			tasks::TaskRunner::AnalyzeFunction make_analyzer() override
			{
				return [](const std::stop_token&, const tasks::ProgressFunction& progress)
				{
					progress(1, 4);
					return tasks::TaskPlan{};
				};
			}
			tasks::RunOptions build_run_options() override { return {}; }
		};

		void test_main_window_host(Reporter& reporter)
		{
			reporter.section(L"MainWindow task switching and fullscreen host integration");
			std::vector<core::move_only_function<void()>> background, uiQueue;
			::platform::executor executor;
			executor.background = [&background](core::move_only_function<void()> work)
			{
				background.push_back(std::move(work));
				return true;
			};
			executor.foreground = [&uiQueue](core::move_only_function<void()> work)
			{
				uiQueue.push_back(std::move(work));
				return true;
			};
			const auto drain = [](auto& queue)
			{
				while (!queue.empty())
				{
					auto work = std::move(queue.front());
					queue.erase(queue.begin());
					work();
				}
			};
			MainWindowAccess host;
			reporter.check(host.create(), L"the window makes its bars, panes and commands in a recording frame");
			reporter.check(host.tree_shown() && host.splitter_visible() && host.modes_shown() && host.canvas_shown(),
			               L"browsing initially shows the folder tree, splitter, modes and canvas");
			reporter.check(host.title_bar()->navigation() &&
			                   host.title_bar()->address() ==
			                       static_cast<::ui::control*>(host.window->breadcrumbs().get()),
			               L"browsing shows the history, the breadcrumbs and the main menu in the title bar");
			reporter.check(host.title_bar()->logo() &&
			                   host.title_bar()->logo()->dimensions() == ::core::sizei{128, 128},
			               L"the title bar starts with ImageWalker's own artwork, embedded on every platform");
			host.folders();
			reporter.check(!host.tree_shown() && !host.splitter_visible(),
			               L"the Folders mode command hides both tree and splitter");
			host.folders();
			const auto originalBounds = host.center_bounds();
			// The window keeps each task it is given, and lets it go as it closes: the test knows one by its pane's
			// frame - gone once the task is - and touches it only while the window holds it.
			auto made = make_task<HostedTestTask>(executor);
			auto& task = made->host();
			const auto taskFrame = made->frame().id();
			task.set_mode_id(3);
			reporter.check(host.set_task(std::move(made)), L"MainWindow accepts an idle task");
			reporter.check(!host.can_undo(), L"an ordinary task cannot invoke the global file history");
			task.undoAvailable = true;
			reporter.check(host.can_undo(), L"a task can expose its reversible draft to the host");
			host.undo();
			reporter.check(task.undoCount == 1 && host.task() == &task && !host.can_undo(),
			               L"host Undo routes to the task draft without closing it or changing file history");
			reporter.check(host.task_shown() && !host.canvas_shown() && !host.tree_shown() &&
			                   !host.splitter_visible() && !host.modes_shown(),
			               L"a task takes the body in a pane of its own and hides Items and its sidebars");
			reporter.check(host.root->title() == "Host integration - ImageWalker 3.0" &&
			                   host.center_bounds().width > originalBounds.width &&
			                   rect_equals(host.task_bounds(), host.center_bounds()),
			               L"task entry updates the title and expands into the former tree area");
			reporter.check(!host.title_bar()->navigation() && host.title_bar()->name() == "Host integration",
			               L"the title bar names the task in place of the history and address");
			const auto& taskLayout = host.title_bar()->arrangement();
			const auto close = host.window->find_command("task_close")->command();
			const auto shownControls = host.title_bar()->shown();
			const auto closeBar = std::ranges::find_if(shownControls, [&](auto* const control)
			{
				const auto* const bar = control->traits.kind == ::ui::control_kind::toolbar
				                            ? static_cast<const ::ui::toolbar*>(control)
				                            : nullptr;
				return bar && !bar->button_bounds(close).is_empty();
			});
			reporter.check(closeBar != shownControls.end() && close->icon == icon_index::close &&
			                   (*closeBar)->bounds.left > taskLayout.menu.right &&
			                   (*closeBar)->bounds.right < taskLayout.caption.left,
			               L"Close task is the rightmost app button, separate from the window's Close");
			task.publish_status(L"Review status");
			reporter.check(host.status_text() == "Review status", L"TaskView status reaches the window's status bar");
			host.information_progress();
			reporter.check(host.status_text() == "Review status",
			               L"background Items metadata progress cannot replace task status");
			const auto commands = host.task_commands();
			reporter.check(commands.size() == 3 && commands.back() && commands.back()->id() == "task_run",
			               L"the status bar ends with the task's commands, Run last");
			host.resize({0, 0, 780, 520});
			reporter.check(rect_equals(host.task_bounds(), host.center_bounds()) && host.task_bounds().right() < 780,
			               L"host resize resizes the active task");

			task.analyze();
			reporter.check(task.busy() && !background.empty(), L"analysis runs through the task's own executor");
			auto replacement = make_task<HostedTestTask>(executor);
			const auto replacementFrame = replacement->frame().id();
			reporter.check(!host.set_task(std::move(replacement)) && host.task() == &task &&
			                   !::ui::find_frame(replacementFrame),
			               L"a close veto retains the active task and lets its replacement go");
			host.fullscreen();
			reporter.check(!host.fullscreen_state() && host.task() == &task && host.root->fullscreenChanges == 0,
			               L"the mode-bar fullscreen command honors a busy task's close veto");
			drain(background);
			if (!uiQueue.empty())
			{
				auto progress = std::move(uiQueue.front());
				uiQueue.erase(uiQueue.begin());
				progress();
				const auto shown = host.status_progress();
				reporter.check(shown && std::abs(*shown - 0.25) < 0.001, L"task progress reaches the status bar");
			}
			drain(uiQueue);
			reporter.check(!task.busy(), L"the UI completion releases analysis ownership");
			host.fullscreen();
			reporter.check(!host.task() && host.fullscreen_state() && host.root->fullscreen && host.canvas_shown() &&
			                   !host.tree_shown() && !host.modes_shown() && host.task_commands().empty() &&
			                   !host.bars_shown(),
			               L"entering fullscreen closes the idle task, restores Items and hides the bars and sidebars");
			reporter.check(!::ui::find_frame(taskFrame), L"leaving a task destroys its pane");
			host.set_fullscreen(true);
			reporter.check(host.root->fullscreenChanges == 1, L"reentering fullscreen is idempotent");
			host.fullscreen();
			reporter.check(!host.fullscreen_state() && !host.root->fullscreen && host.tree_shown() &&
			                   host.splitter_visible() && host.modes_shown() && host.bars_shown() &&
			                   host.title_bar()->navigation(),
			               L"leaving fullscreen restores the bars and the saved browsing panes");

			reporter.check(host.set_task(make_task<HostedTestTask>(executor)),
			               L"another task opens once the first has closed");
			reporter.check(host.window->escape_active_view() && !host.task() && host.canvas_shown() &&
			                   host.modes_shown() && host.root->closes == 0,
			               L"Escape closes the task and restores Items and its sidebars without exiting");

			auto reopened = make_task<HostedTestTask>(executor);
			auto& cancelling = reopened->host();
			const auto cancellingFrame = reopened->frame().id();
			cancelling.confirmClose = true;
			reporter.check(host.set_task(std::move(reopened)), L"the host can reopen a task after Close");
			cancelling.analyze();
			host.exit();
			reporter.check(host.task() == &cancelling && cancelling.closing() && host.root->closes == 0,
			               L"application exit waits for an accepted cancellation rather than destroying a busy task");
			drain(background);
			drain(uiQueue);
			reporter.check(!host.task() && host.root->closes == 1 && !::ui::find_frame(cancellingFrame),
			               L"the task's deferred closed callback completes pending application exit exactly once");

			// A blocking file operation (Copy/Move/Rename/Undo) refuses window exit and folder navigation while active.
			host.set_file_operation_active(true);
			const int closesBefore = host.root->closes;
			host.exit();
			reporter.check(!host.can_exit() && host.root->closes == closesBefore &&
			                   !host.window->open_folder(paths::module_folder()),
			               L"an active file operation blocks window exit and re-entrant folder navigation");
			host.set_file_operation_active(false);
			reporter.check(host.can_exit(), L"window exit is allowed again once the file operation finishes");

			// The keyboard as the frame layer gives it, in a headless window: the canvas has it to start with, a task
			// takes it in its pane, and closing the task gives it back to the canvas.
			MainWindowAccess shown(nullptr, MainWindowAccess::Frame::headless);
			shown.create();
			const auto& canvasFrame = shown.canvas_pane().frame();
			reporter.check(canvasFrame.has_focus(), L"the canvas has the keyboard to start with");
			reporter.check(shown.set_task(make_task<HostedTestTask>(executor)) && shown.task_pane() &&
			                   shown.task_pane()->frame().has_focus() && !canvasFrame.has_focus(),
			               L"a task takes the body in a pane of its own, with the keyboard");
			reporter.check(shown.window->escape_active_view() && !shown.task() && canvasFrame.has_focus(),
			               L"closing a task gives the keyboard back to the canvas");
		}

		void test_canvas_refresh(Reporter& reporter)
		{
			reporter.section(L"ImageCanvas refresh and fullscreen command targets");
			std::error_code error;
			const auto root = system_fixtures::fixture_folder(L"iw30-canvas-refresh");
			const auto gone = root / L"gone";
			const auto kept = root / L"kept";
			std::filesystem::create_directories(gone, error);
			std::filesystem::create_directories(kept, error);
			// In a headless window, which keeps what the canvas draws again.
			MainWindowAccess host(nullptr, MainWindowAccess::Frame::headless);
			reporter.check(host.create(), L"the canvas host is created");
			auto& canvas = host.image_canvas();
			canvas.set_items({{gone, files::ItemKind::folder}, {kept, files::ItemKind::folder}}, 2);
			canvas.load(gone);
			reporter.check(paths::equal(canvas.path(), gone), L"the folder is displayed");
			std::vector<app::pointi> contextPoints;
			canvas.set_context_menu_handler([&contextPoints](const app::pointi point)
			{ contextPoints.push_back(point); });
			const auto screen = host.canvas_to_screen({17, 23});
			host.window->menu(screen);
			reporter.check(contextPoints == std::vector<app::pointi>{app::pointi(screen)},
			               L"the window asks the canvas under the pointer for its menu, in screen coordinates");
			canvas.on_pinch({20, 20}, 0, true);
			const auto handled = canvas.on_pinch({20, 20}, 88, false);
			reporter.check(handled && !canvas.fit(), L"a pinch distance change leaves fit mode");
			// A fitted picture has nowhere to pan to, so the pan follows the pinch.
			auto& record = ::ui::test::record(host.window->frame());
			record.invalidated.clear();
			canvas.pan_start({10, 10});
			canvas.pan({10, 10}, {24, 31});
			canvas.pan_end({10, 10}, {24, 31});
			const core::recti region = host.canvas_pane().bounds;
			const auto inside = [region](const core::recti area)
			{
				return region.intersection(area) == area;
			};
			reporter.check(!record.invalidated.empty() && std::ranges::all_of(record.invalidated, inside),
			               L"a pan draws the image canvas again, its region of the window alone");
			canvas.set_items({{gone, files::ItemKind::folder}, {kept, files::ItemKind::folder}}, 2);
			reporter.check(paths::equal(canvas.path(), gone), L"a refresh keeps a displayed item that is still listed");
			canvas.select_index(0, false, false);
			canvas.set_fullscreen(true);
			canvas.select_index(1, false, false);
			reporter.check(
				canvas.selected_paths() == std::vector<std::filesystem::path>{kept} && canvas.selection_count() == 1 &&
					canvas.focused_index() == 1,
				L"fullscreen file commands target the visible selection rather than the saved browsing selection");
			canvas.select_index(0, false, true);
			reporter.check(canvas.selection_count() == 2 && canvas.selected_paths().size() == 2 &&
			                   canvas.focused_index() == 0,
			               L"fullscreen command counts and focus agree with a comparison selection");
			canvas.set_items({{kept, files::ItemKind::folder}, {gone, files::ItemKind::folder}}, 2);
			reporter.check(canvas.selection_count() == 2 && canvas.focused_index() == 1,
			               L"a fullscreen refresh restores its own selection and focus by path");
			canvas.set_fullscreen(false);
			reporter.check(canvas.selected_paths() == std::vector<std::filesystem::path>{gone} &&
			                   canvas.selection_count() == 1 && canvas.focused_index() == 1,
			               L"leaving fullscreen after a refresh restores the independent browsing selection");
			std::filesystem::remove(gone, error);
			canvas.set_items({{kept, files::ItemKind::folder}}, 1);
			reporter.check(canvas.path().empty(),
			               L"a refresh stops showing an item that was moved, renamed or deleted");
			canvas.load(kept);
			canvas.set_items({}, 0);
			reporter.check(paths::equal(canvas.path(), kept),
			               L"an item that still exists stays on show after browsing to another folder");
			std::filesystem::remove_all(root, error);
		}

		void test_browser_keys(Reporter& reporter)
		{
			reporter.section(L"Diffractor's keys: Enter, Space, Shift+Space, F11 and Escape");
			const auto root = system_fixtures::fixture_folder(L"iw30-browser-keys");
			std::error_code error;
			const auto folder = root / L"folder";
			std::filesystem::create_directories(folder, error);
			const auto first = root / L"one.png";
			const auto audio = root / L"sound.wav";
			const auto second = root / L"two.png";
			for (const auto& file : {first, audio, second}) std::ofstream(file, std::ios::binary) << "undecodable";
			const ::core::scope_exit cleanup([&] { std::filesystem::remove_all(root, error); });
			MainWindowAccess host;
			reporter.check(host.create(), L"the keyboard test window is created");
			auto& canvas = host.image_canvas();
			const std::vector<files::FolderItem> items{{folder, files::ItemKind::folder},
			                                           {first, files::ItemKind::image},
			                                           {audio, files::ItemKind::audio},
			                                           {second, files::ItemKind::image}};
			canvas.set_items(items, items.size());
			using k = ::platform::key;
			const auto press = [&host](const ::platform::key key, const ::platform::key_state keys = {})
			{
				return host.window->key(key, keys);
			};

			canvas.clear_selection();
			press(k::enter);
			reporter.check(canvas.selected_paths() == std::vector{folder} && host.window->folder().empty(),
			               L"Enter with nothing selected selects the next item, and a folder it reaches stays closed");
			press(k::enter);
			reporter.check(paths::equal(host.window->folder(), folder), L"Enter opens a folder selected alone");
			canvas.set_items(items, items.size());
			canvas.select_index(1, false, false);
			press(k::space);
			reporter.check(!canvas.slideshow() && !canvas.media_playing() && canvas.focused_index() == 1,
			               L"Space with a photo selected neither plays nor moves on");
			press(k::enter);
			reporter.check(host.fullscreen_state() && paths::equal(canvas.path(), first),
			               L"Enter shows a selection of photos full screen");
			press(k::enter);
			reporter.check(host.fullscreen_state() && paths::equal(canvas.path(), audio),
			               L"Enter in full screen moves on to the next photo, video or sound");
			press(k::escape);
			reporter.check(!host.fullscreen_state() && !host.root->closes,
			               L"Escape leaves full screen without quitting");
			press(k::f11);
			reporter.check(host.fullscreen_state(), L"F11 shows full screen");
			press(k::space, {.control = true, .shift = true});
			reporter.check(!host.fullscreen_state(), L"Ctrl+Shift+Space leaves full screen again");
			canvas.select_index(1, false, false);
			press(k::space, {.shift = true});
			reporter.check(canvas.slideshow() && paths::equal(canvas.path(), first),
			               L"Shift+Space starts a slideshow from the photo selected");
			press(k::space);
			reporter.check(!canvas.slideshow(), L"Space stops a slideshow, as it pauses what plays");
			press(k::space, {.shift = true});
			canvas.select_index(3, false, false);
			reporter.check(!canvas.slideshow(), L"selecting another item stops a slideshow");
			press(k::space, {.shift = true});
			press(k::escape);
			reporter.check(!canvas.slideshow() && !host.fullscreen_state() && !host.root->closes,
			               L"Escape stops a slideshow first");
			canvas.select_index(1, false, false);
			canvas.select_index(3, false, true);
			reporter.check(canvas.display_form() == display::Form::comparison,
			               L"two photos selected are compared side by side");
			canvas.select_index(2, false, true);
			reporter.check(canvas.display_form() == display::Form::summary,
			               L"three items selected show as a summary of the selection");
			press(k::enter);
			reporter.check(host.fullscreen_state() && paths::equal(canvas.path(), first),
			               L"Enter shows a selection of photos and sounds full screen from its first");
			press(k::escape);
		}

		void test_folder_scan_completion(Reporter& reporter)
		{
			reporter.section(L"MainWindow folder scan failures");
			MainWindowAccess host;
			reporter.check(host.create(), L"the folder scan host is created");
			const std::filesystem::path folder = L"C:\\reviewed-folder";
			host.begin_folder_scan(folder, 1);
			host.thumbnail_progress(0, 0);
			reporter.check(host.scanning(), L"a thumbnail progress report cannot end a folder scan still reading");
			host.finish_folder_scan(1, folder, {{folder / L"retained", files::ItemKind::folder}});
			reporter.check(host.collection_load_state() == LoadState::ready && host.collection_size() == 1,
			               L"a successful scan publishes the reviewed folder contents");
			reporter.check(host.remembered_folder() == folder,
			               L"a successful scan becomes the folder restored at the next launch");
			host.begin_folder_scan(folder, 2);
			const auto denied = std::make_error_code(std::errc::permission_denied);
			host.finish_folder_scan(1, folder, {}, denied);
			reporter.check(host.collection_load_state() == LoadState::loading && host.collection_size() == 1,
			               L"a stale scan failure cannot replace a newer folder request");
			host.finish_folder_scan(2, folder, {}, denied);
			reporter.check(
				host.collection_load_state() == LoadState::failed && host.collection_size() == 1 &&
					host.status_text().contains("Could not read") && !host.scanning(),
				L"a failed refresh retains known contents and reports failure instead of an empty successful scan");
			const auto unavailable = folder / L"unavailable";
			host.begin_folder_scan(unavailable, 3);
			host.finish_folder_scan(3, unavailable, {}, denied);
			reporter.check(host.remembered_folder() == folder,
			               L"a folder that failed to load cannot replace the last usable startup folder");
			host.begin_folder_scan(folder, 4);
			host.finish_folder_scan(4, folder, {});
			reporter.check(host.collection_load_state() == LoadState::ready && host.collection_size() == 0 &&
			                   !host.status_text().contains("Could not read"),
			               L"a later successful scan clears the previous failure");
			host.set_photos_only(true);
			const auto audio = folder / L"explicit.mp3";
			host.begin_folder_scan(folder, 5);
			host.finish_folder_scan(5, folder, {{audio, files::ItemKind::audio}}, {}, audio);
			reporter.check(!host.task() && paths::equal(host.image_canvas().path(), audio) &&
			                   host.image_canvas().selection_count() == 0,
			               L"an explicitly opened audio file stays in Browse even with Photos Only on");
			host.image_canvas().stop_media();
		}

		void test_startup_dispatch(Reporter& reporter)
		{
			reporter.section(L"startup UI dispatch");
			const auto delivered = std::make_shared<std::atomic_bool>(false);
			::platform::run_ui([delivered] { delivered->store(true); });
			::platform::pump_ui_tasks(std::chrono::seconds(1));
			reporter.check(delivered->load(),
			               L"startup workers can queue UI completion before the outer message loop starts");
		}

		void test_clipboard_file_operation(Reporter& reporter)
		{
			reporter.section(L"clipboard file operations");
			reporter.check(!::platform::set_clipboard(std::vector<core::file_path>{}, std::vector<core::folder_path>{},
			                                          {}, false),
			               L"putting no files on the clipboard is refused rather than clearing it");
		}

		void test_color(Reporter& reporter)
		{
			reporter.section(L"color");
			constexpr color value{0x12, 0x34, 0x56, 0x78};
			reporter.check(value.a == 0x78, L"color exposes RGBA channels");
			reporter.check(value.pack() == 0x00563412, L"color packs to COLORREF byte order");
			reporter.check(color::from_packed(value.pack(), value.a) == value, L"packed color round-trips");
			reporter.check(colors::black.pack() == 0x00000000, L"black palette color is stable");
			reporter.check(colors::dark_gray.pack() == 0x00373737, L"dark gray palette color is stable");
			reporter.check(colors::light_gray.pack() == 0x00eeeeee, L"light gray palette color is stable");
			reporter.check(colors::light_gray.with_alpha(42) == color{238, 238, 238, 42},
			               L"with_alpha preserves RGB channels");
			reporter.check(theme::handle_color(false, false, false) == theme::color_of(theme::Role::face),
			               L"an idle handle uses the system face color");
			reporter.check(theme::handle_color(true, true, true) == theme::color_of(theme::Role::highlight),
			               L"a selected handle takes precedence over hover and checked state");
		}

		void test_appearance(Reporter& reporter)
		{
			using theme::Appearance;
			using theme::Look;
			using theme::Role;
			reporter.section(L"Light and dark appearance");
			reporter.check(theme::look_for(Appearance::system, false, false) == Look::light &&
			                   theme::look_for(Appearance::system, true, false) == Look::dark &&
			                   theme::look_for(Appearance::light, true, false) == Look::light &&
			                   theme::look_for(Appearance::dark, false, false) == Look::dark,
			               L"the system's appearance is followed unless the user chooses light or dark");
			reporter.check(theme::look_for(Appearance::light, false, true) == Look::contrast &&
			                   theme::look_for(Appearance::dark, true, true) == Look::contrast &&
			                   theme::look_for(Appearance::system, false, true) == Look::contrast,
			               L"a contrast theme overrides every choice, as its colours are the user's own");
			const auto luminance = [](const color value)
			{
				const auto linear = [](const std::uint8_t channel)
				{
					const double s = channel / 255.0;
					return s <= 0.04045 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
				};
				return 0.2126 * linear(value.r) + 0.7152 * linear(value.g) + 0.0722 * linear(value.b);
			};
			const auto dark = [](const Role role)
			{
				return theme::color_of(Look::dark, role);
			};
			const auto light = [](const Role role)
			{
				return theme::color_of(Look::light, role);
			};
			reporter.check(luminance(dark(Role::window)) < 0.05 && luminance(dark(Role::face)) < 0.05,
			               L"dark mode darkens the canvas and panes without tinting photos");
			reporter.check(luminance(light(Role::face)) > 0.8 && luminance(light(Role::buttonText)) < 0.05,
			               L"light mode keeps light panes and dark labels");
			for (const auto look : {Look::light, Look::dark, Look::contrast})
			{
				const auto palette = theme::palette(look);
				reporter.check(palette.toolbar_background == theme::packed(theme::color_of(look, Role::bar)) &&
				                   palette.menu_text == theme::packed(theme::color_of(look, Role::buttonText)) &&
				                   palette.view_text == theme::packed(theme::color_of(look, Role::windowText)) &&
				                   palette.view_selected_background ==
				                       theme::packed(theme::color_of(look, Role::highlight)),
				               L"libdesktop's bars, menus and views draw in the look's own colours");
			}
			for (const auto look : {Look::light, Look::dark})
				for (const auto& [text, background] :
				     {std::pair{Role::windowText, Role::window}, std::pair{Role::buttonText, Role::face},
				      std::pair{Role::buttonText, Role::bar}, std::pair{Role::grayText, Role::face},
				      std::pair{Role::buttonText, Role::hover}, std::pair{Role::highlightText, Role::highlight},
				      std::pair{Role::warningText, Role::face}})
				{
					const auto lighter = (std::max)(luminance(theme::color_of(look, text)),
					                                luminance(theme::color_of(look, background)));
					const auto darker = (std::min)(luminance(theme::color_of(look, text)),
					                               luminance(theme::color_of(look, background)));
					reporter.check((lighter + 0.05) / (darker + 0.05) >= 4.5,
					               look == Look::dark ? L"dark-mode text remains readable on its background"
					                                  : L"light-mode text remains readable on its background");
				}
			const auto darkPalette = theme::palette(Look::dark);
			const auto darkField = color::from_packed(darkPalette.edit_background);
			const auto darkFieldText = color::from_packed(darkPalette.edit_text);
			reporter.check(luminance(darkField) < 0.05 && luminance(darkFieldText) > 0.9,
			               L"dark mode types into dark fields with white text: the breadcrumbs, address and dialogs");
			const auto lightPalette = theme::palette(Look::light);
			const auto lightField = luminance(color::from_packed(lightPalette.edit_background));
			const auto lightFieldText = luminance(color::from_packed(lightPalette.edit_text));
			reporter.check((lightField + 0.05) / (lightFieldText + 0.05) >= 4.5,
			               L"light mode keeps light fields with dark text");
			system_fixtures::check_contrast_colours(reporter);
		}

		void test_dpi_metrics(Reporter& reporter)
		{
			reporter.section(L"ui DPI metrics");
			reporter.check(ui::scale_metric(24, 96) == 24, L"96 DPI preserves logical metrics");
			reporter.check(ui::scale_metric(24, 120) == 30, L"125% DPI scales logical metrics");
			reporter.check(ui::scale_metric(24, 144) == 36, L"150% DPI scales logical metrics");
			reporter.check(ui::scale_metric(24, 192) == 48, L"200% DPI scales logical metrics");
			reporter.check(ui::unscale_metric(48, 192) == 24, L"physical metrics round-trip at 200% DPI");
			reporter.check(ui::scale_metric(7, 0) == 7, L"a missing DPI falls back to 96 DPI");
		}

		void test_commands(Reporter& reporter)
		{
			reporter.section(L"window commands");
			reporter.check(without_mnemonic("&Refresh") == "Refresh" &&
			                   without_mnemonic("Folder &tree") == "Folder tree",
			               L"a bubble shows a menu name without its mnemonic marker");
			reporter.check(without_mnemonic("R&&D") == "R&D" && without_mnemonic("Fit&") == "Fit&",
			               L"a doubled ampersand shows as one, and a trailing one stays");
			bool on = false;
			const auto toggle = make_command(
				{.id = "toggle", .text = "&Toggle", .icon = icon_index::pin, .invoke = [&on] {
				on = !on;
			}, .enabled = [] { return true; }, .checked = [&on] { return on; }, .label = [&on] {
				return std::string(on ? "On" : "Off");
			}});
			toggle->command()->invoke();
			toggle->refresh();
			reporter.check(on && toggle->command()->checked && toggle->command()->toolbar_text == "On" &&
			                   toggle->command()->tooltip_text == "Toggle",
			               L"a command's state, its label and its bubble come from its spec when it is refreshed");
			bool allowed = false;
			int runs = 0;
			const auto guarded = make_command({.id = "guarded", .text = "&Guarded", .invoke = [&runs] {
				++runs;
			}, .enabled = [&allowed] { return allowed; }});
			allowed = true;
			const auto ranAllowed = ::ui::run_command(guarded->command());
			allowed = false;
			const auto ranRefused = ::ui::run_command(guarded->command());
			reporter.check(ranAllowed && !ranRefused && runs == 1 && !guarded->command()->enable,
			               L"a menu row, a button, a key or an agent runs a command as its spec says it may now, "
			               L"whatever it last showed");

			MainWindowAccess host;
			reporter.check(host.create(), L"the command test window is created");
			std::set<std::string> ids;
			std::set<std::pair<::platform::key, std::uint32_t>> keys;
			bool named = true, uniqueKeys = true, iconed = true;
			for (const auto& command : host.window->commands())
			{
				named = named && !command->id().empty() && !command->command()->text.empty();
				ids.insert(command->id());
				for (const auto& key : command->command()->accelerators)
					uniqueKeys = keys.insert({key.key, key.key_state}).second && uniqueKeys;
			}
			reporter.check(named && ids.size() == host.window->commands().size(),
			               L"every command has a name and an id of its own, which an agent runs it by");
			reporter.check(uniqueKeys, L"no two commands share a shortcut key");
			for (auto* const control : host.window->bar_controls())
				if (control->traits.kind == ::ui::control_kind::toolbar)
				{
					const auto* const bar = static_cast<const ::ui::toolbar*>(control);
					for (const auto& button : bar->buttons())
						iconed = iconed && button.command &&
						         (button.command->icon != icon_index::none || !button.command->toolbar_text.empty());
				}
			reporter.check(iconed, L"every button on the title and status bars shows an icon or a label");
		}

		std::string command_id(const ::ui::command_ptr& command)
		{
			return command ? command->id : std::string{};
		}

		// The "..." menu, as Chrome's and Diffractor's are laid out, and the same as Rethinkify's and Potato's.
		void test_main_menu(Reporter& reporter)
		{
			reporter.section(L"The \"...\" menu");
			MainWindowAccess host;
			reporter.check(host.create(), L"the menu test window is created");
			const auto menu = host.main_menu();
			std::vector<std::string> shape;
			shape.reserve(menu.size());
			for (const auto& row : menu)
				shape.push_back(!row                    ? "|"
				                : !row->buttons.empty() ? "[" + row->text + "]"
				                : row->menu             ? without_mnemonic(row->text) + ">"
				                                        : command_id(row));
			const std::vector<std::string>
				expected{"open_folder", "open_file", "|",     "[Edit]", "|",       "[Zoom]",       "play",
			             "slideshow",   "mute",      "|",     "edit",   "convert", "batch_rename", "Organize>",
			             "|",           "Settings>", "Help>", "|",      "exit"};
			reporter.check(shape == expected, L"the menu opens things first, then the Edit and Zoom rows with what "
			                                  L"plays, the tools and Organize, settings, help and Exit");
			const auto buttons = [&menu](const std::string_view text)
			{
				std::vector<std::string> ids;
				for (const auto& row : menu)
					if (row && row->text == text)
						for (const auto& button : row->buttons) ids.push_back(command_id(button));
				return ids;
			};
			reporter.check(
				buttons("Edit") == std::vector<std::string>{"cut", "copy", "paste"} &&
					buttons("Zoom") == std::vector<std::string>{"zoom_out", "zoom_level", "zoom_in", "fullscreen"},
				L"Cut, Copy and Paste share a row, as Zoom out, the zoom, Zoom in and Full screen share another");
			bool iconed = true, keyed = true, explained = true;
			std::set<std::string> listed;
			const std::function<void(const std::vector<::ui::command_ptr>&)> visit = [&](const auto& rows)
			{
				for (const auto& row : rows)
				{
					if (!row || row->content) continue;
					if (!row->buttons.empty())
					{
						visit(row->buttons);
						continue;
					}
					iconed = iconed && (row->icon != icon_index::none || command_id(row) == "zoom_level");
					if (row->menu)
					{
						visit(row->menu());
						continue;
					}
					listed.insert(command_id(row));
					keyed = keyed && (row->accelerators.empty() || !::ui::accelerator_text(*row).empty());
					explained = explained && (row->enable || !row->disabled_reason.empty());
				}
			};
			visit(menu);
			reporter.check(iconed && keyed, L"every item has its icon, and its keys where it has a shortcut");
			reporter.check(explained, L"every item the menu dims says why");
			reporter.check(listed.contains("appearance_system") && listed.contains("appearance_light") &&
			                   listed.contains("appearance_dark") && listed.contains("help") &&
			                   listed.contains("check_for_updates") && listed.contains("about") &&
			                   listed.contains("copy_to_folder") && listed.contains("undo"),
			               L"Settings holds the theme, Help the guide, Check for updates and About, and Organize what "
			               L"is done to files");
			const auto more = host.window->find_command("menu");
			const auto alt_menu_ok = ::platform::alt_activates_menu_bar
			                             ? (more && more->command()->accelerators.size() == 1 &&
			                                more->command()->accelerators.front().key == ::platform::key::f &&
			                                (more->command()->accelerators.front().key_state &
			                                 ::platform::keyboard_accelerator_t::alt) != 0)
			                             : (more && more->command()->accelerators.empty());
			reporter.check(more && more->command()->menu && more->command()->menu().size() == menu.size() &&
			                   alt_menu_ok,
			               L"\"...\" drops the menu down from its button, and Alt+F drops it where Alt opens menus");
			reporter.check(::ui::parse_mnemonic(host.window->find_command("cut")->command()->text).text == "Cut" &&
			                   ::ui::parse_mnemonic(host.window->find_command("exit")->command()->text).text == "Exit",
			               L"labels mark their letters as Windows' do, anywhere in a word: Cu&t is Cut");
		}

		// The agent session's side of the window: what each command needs of a session, and what ui_state says.
		void test_agent(Reporter& reporter)
		{
			reporter.section(L"The agent session");
			MainWindowAccess host;
			reporter.check(host.create(), L"the agent test window is created");
			const auto needs = [&host](const std::initializer_list<std::string_view> ids, const ::ui::agent_tier tier)
			{
				return std::ranges::all_of(ids, [&host, tier](const std::string_view id)
				{
					const auto command = host.window->find_command(id);
					const auto rule = command ? agent_command_of(command) : ::ui::agent_command{};
					return command && rule.need == tier && (tier == ::ui::agent_tier::read) == rule.why.empty();
				});
			};
			reporter.check(needs({"copy", "cut", "paste", "rename", "delete", "copy_to_folder", "move_to_folder",
			                      "undo"},
			                     ::ui::agent_tier::write),
			               L"a command that changes files or the clipboard needs write, and says why");
			reporter.check(needs({"open_with", "open_with_menu", "show_in_folder", "help"}, ::ui::agent_tier::launch),
			               L"one that opens another program or a folder on the desktop needs launch");
			reporter.check(needs({"check_for_updates"}, ::ui::agent_tier::network),
			               L"checking for updates needs network");
			reporter.check(needs({"open_folder", "view_details", "fullscreen", "play", "menu", "options", "convert",
			                      "folder_tree"},
			                     ::ui::agent_tier::read),
			               L"browsing, viewing, playing and opening a task need nothing more than reading");
			Agent agent(host.window);
			const auto commands = agent.agent_commands();
			const auto refused = [&commands](const std::string_view name, const bool userMayRun)
			{
				return std::ranges::any_of(commands, [name, userMayRun](const ::ui::agent_command& c)
				{ return c.name == name && c.need == ::ui::agent_tier::refused && c.user_may_run == userMayRun; });
			};
			reporter.check(refused("exit", true) && refused("close_window", true) && refused("new_version", false),
			               L"Exit and Close are left to the user watching, and installing a new version is refused");

			const std::filesystem::path folder = L"agent-folder";
			host.begin_folder_scan(folder, 1);
			reporter.check(!agent.agent_busy().empty(), L"a folder being read keeps the session waiting");
			host.finish_folder_scan(1, folder,
			                        {{folder / L"one", files::ItemKind::folder},
			                         {folder / L"two", files::ItemKind::folder},
			                         {folder / L"three", files::ItemKind::folder}});
			reporter.check(agent.agent_busy().empty(), L"once it has been read the window has settled");
			::core::json::writer json;
			json.object();
			const auto text = agent.agent_view(json, 2);
			json.end_object();
			const auto view = json.str();
			reporter.check(view.find(R"("items":3,"shown":["one","three"])") != std::string::npos &&
			                   view.find(R"("view":"thumbnails")") != std::string::npos &&
			                   text.contains("agent-folder - thumbnails view: 3 items"),
			               L"ui_state names the folder's items and its view, listing no more of them than asked");
			reporter.check(view.find(R"("playback":{"volume":100,"muted":false,"auto_play":false,"auto_advance":false,)"
			                         R"("resume":true,"repeat":"none","audio_output":"default"})") != std::string::npos,
			               L"and the playback options, as the Playback menu shows them");
		}

		void test_places(Reporter& reporter)
		{
			reporter.section(L"The side bar's places");
			const std::filesystem::path home = std::filesystem::path(L"home") / L"someone";
			const auto known = [&home](const ::platform::known_folder folder) -> std::filesystem::path
			{
				switch (folder)
				{
				case ::platform::known_folder::pictures: return home / L"Pictures";
				case ::platform::known_folder::video: return home / L"Videos";
				case ::platform::known_folder::music: return home / L"Music";
				case ::platform::known_folder::documents: return home / L"Documents";
				// A desktop that is the documents folder is listed once.
				case ::platform::known_folder::desktop: return home / L"Documents";
				default: return {};
				}
			};
			const auto places = paths::places(known);
			reporter.check(places.size() == 4 && places[0].folder == ::platform::known_folder::pictures &&
			                   places[1].folder == ::platform::known_folder::video &&
			                   places[2].folder == ::platform::known_folder::music &&
			                   places[3].folder == ::platform::known_folder::documents &&
			                   paths::equal(places[1].path, home / L"Videos"),
			               L"the side bar lists Pictures, Videos and Music, then the rest this machine has, each once");
			MainWindowAccess host;
			reporter.check(host.create(), L"the side bar's window is created");
			const auto& shortcuts = host.window->mode_bar().shortcuts();
			bool matched = shortcuts.size() >= host.places().size() &&
			               std::ranges::none_of(shortcuts,
			                                    [](const ModeBar::Button& b) { return b.caption == L"Pin"; });
			for (size_t index = 0; matched && index < host.places().size(); ++index)
				matched = paths::equal(shortcuts[index].path, host.places()[index].path) &&
				          !shortcuts[index].removable && shortcuts[index].glyph != ModeBar::Glyph::folder;
			reporter
				.check(matched,
			           L"the side bar shows the system's places first, each with its own symbol, and no Pin button");
		}

		void test_display_model(Reporter& reporter)
		{
			reporter.section(L"What a selection shows as, and what Enter does with it");
			using enum files::ItemKind;
			using display::Form;
			const auto form = [](std::initializer_list<files::ItemKind> kinds)
			{
				return display::choose(std::vector<files::ItemKind>(kinds));
			};
			reporter.check(form({}) == Form::none && form({image}) == Form::photo && form({video}) == Form::media &&
			                   form({audio}) == Form::media && form({folder}) == Form::folder &&
			                   form({document}) == Form::file,
			               L"one photo is the photo, one video or sound the player, and a folder or a file its facts");
			reporter.check(form({image, image}) == Form::comparison && form({video, video}) == Form::comparison &&
			                   form({image, video}) == Form::summary && form({audio, audio}) == Form::summary &&
			                   form({image, image, image}) == Form::summary,
			               L"two photos or two videos are compared side by side, and anything else is summarized");
			using display::Enter;
			const auto enter = [](std::initializer_list<files::ItemKind> kinds, const bool fullscreen)
			{
				return display::enter_action(std::vector<files::ItemKind>(kinds), fullscreen);
			};
			reporter.check(enter({}, false) == Enter::selectNext && enter({folder}, false) == Enter::openFolder &&
			                   enter({folder, image}, false) == Enter::nothing &&
			                   enter({image, video, audio}, false) == Enter::fullscreen &&
			                   enter({image}, true) == Enter::nextItem &&
			                   enter({document}, false) == Enter::openWithSystem &&
			                   enter({image, document}, false) == Enter::openWithSystem,
			               L"Enter opens a folder, shows photos, videos and sounds full screen or moves on, and opens "
			               L"anything else in its own application");

			files::FolderItem photo{L"beach.jpg", image, 2'500'000};
			photo.hasSize = true;
			photo.width = 4000;
			photo.height = 3000;
			files::Metadata facts;
			facts.title = L"Beach";
			facts.rating = 4;
			facts.camera = L"Canon EOS R5";
			facts.exposure = L"1/250 s";
			facts.aperture = L"f/8";
			facts.latitude = 51.5;
			facts.longitude = -0.125;
			facts.place = L"London";
			facts.taken = 1'700'000'000;
			const auto panel = display::single(photo, &facts);
			const auto says = [&panel](const std::wstring_view text)
			{
				return std::ranges::any_of(panel.rows,
				                           [text](const display::Row& row) { return row.text.contains(text); });
			};
			reporter.check(
				panel.title == L"Beach" && panel.rating == 4 && says(L"beach.jpg") && says(L"4000") &&
					says(L"12.0 MP") && says(L"Canon EOS R5") && says(L"f/8") && says(L"London") &&
					says(L"51.5000\u00b0 N") && says(L"2023-11-14"),
				L"one photo states its name, grade, size, pixels, camera, exposure, place and when it was taken");
			reporter.check(display::stars(3) == L"\u2605\u2605\u2605\u2606\u2606" &&
			                   display::stars(-1) == L"Rejected" && display::stars(0).empty(),
			               L"a grade shows as stars, or as rejected");
			auto pair = photo;
			pair.path = L"beach-2.jpg";
			pair.size = 1'000'000;
			auto otherFacts = facts;
			otherFacts.title.clear();
			const auto compared = display::compare(photo, &facts, pair, &otherFacts);
			const auto line = [&compared](const std::wstring_view label)
			{
				const auto found = std::ranges::find(compared.lines, label, &display::Comparison::Line::label);
				return found == compared.lines.end() ? display::Comparison::Line{} : *found;
			};
			reporter.check(compared.names[0] == L"Beach" && compared.names[1] == L"beach-2.jpg" &&
			                   line(L"Camera").second == L"=" && line(L"Size").first != line(L"Size").second &&
			                   line(L"Dimensions").second == line(L"Dimensions").first,
			               L"two compared state each fact side by side, the same once, sizes and pixels always both");
			const std::vector<files::FolderItem> chosen{photo, pair, {L"clip.mp4", video, 10'000'000, {}, 0, 0, true}};
			const std::vector<const files::Metadata*> known{&facts, nullptr, nullptr};
			const auto summary = display::summary(chosen, known, chosen.size());
			const auto summarized = [&summary](const std::wstring_view text)
			{
				return std::ranges::any_of(summary.rows,
				                           [text](const display::Row& row) { return row.text.contains(text); });
			};
			reporter.check(summary.title == L"3 items selected" && summarized(L"2 photos, 1 video") &&
			                   summarized(L"12.9 MB") && summarized(L"Taken 2023-11-14"),
			               L"more than two summarize what they are, their total size and the dates they span");
		}

		void test_item_count(Reporter& reporter)
		{
			reporter.section(L"format::item_count");
			reporter.check(format::item_count(1, 0) == L"1 image" && format::item_count(12, 0) == L"12 images",
			               L"images are counted in the singular and plural");
			reporter.check(format::item_count(0, 15) == L"0 images, 15 folders",
			               L"a folder of folders is not reported as holding images");
			reporter.check(format::item_count(10, 2, 1) == L"10 images, 1 other file, 2 folders",
			               L"files that are not images are counted separately from images");
			reporter.check(format::selection_count(1, 0, 15) == L"1 of 15 items selected (0 images, 15 folders)",
			               L"a selected folder is counted against every item, not as one of no images");
			reporter.check(format::selection_count(2, 27, 0, 3) ==
			                       L"2 of 30 items selected (27 images, 3 other files)" &&
			                   format::selection_count(1, 1, 0) == L"1 of 1 item selected (1 image)",
			               L"a selection is counted against all items, in the singular and plural");
			reporter.check(format::item_count(0, 0, 0, 4, 0) == L"4 videos" &&
			                   format::item_count(1, 0, 0, 3, 0) == L"1 image, 3 videos" &&
			                   format::item_count(0, 1, 0, 0, 17) == L"17 audio, 1 folder" &&
			                   format::selection_count(1, 0, 0, 0, 4, 0) == L"1 of 4 items selected (4 videos)",
			               L"videos and audio are counted under their own names rather than as other files");

			// The dynamic dialog refuses a definition whose fields share an id, so a dialog
			// with two links and default ids would never open.
			const auto about = MainWindowAccess::about_dialog();
			std::set<std::uint32_t> ids;
			for (const auto& field : about.fields) ids.insert(field.id);
			reporter.check(about.fields.size() == 2 && ids.size() == about.fields.size(),
			               L"the About dialog's links have distinct field ids, so the dialog opens");
			reporter.check(about.message.find("Version " IW30_VERSION) != std::string::npos,
			               L"the About dialog names the release version its setup carries");
		}

		void test_supported_images(Reporter& reporter)
		{
			reporter.section(L"files::is_supported_image");
			reporter.check(files::is_supported_image(L"photo.jpg"), L"lowercase jpg is supported");
			reporter.check(files::is_supported_image(L"PHOTO.JPG"), L"uppercase JPG is supported (case-insensitive)");
			reporter.check(files::is_supported_image(L"a.jpeg"), L"jpeg is supported");
			reporter.check(files::is_supported_image(L"a.PnG"), L"mixed-case png is supported");
			reporter.check(files::is_supported_image(L"scan.tiff"), L"tiff is supported");
			if (imaging::supports_extension(L".ico"))
				reporter.check(files::is_supported_image(L"icon.ico"), L"ico is supported");
			else skip(L"ico is supported: icons are decoded by the system's codecs, which decode none here");
			reporter.check(!files::is_supported_image(L"notes.txt"), L"txt is not supported");
			reporter.check(!files::is_supported_image(L"archive.zip"), L"zip is not supported");
			reporter.check(!files::is_supported_image(L"README"), L"extension-less files are not supported");
			reporter.check(!files::is_supported_image(L"trick.jpgx"), L"a superset extension is not supported");
			reporter.check(!files::is_supported_image(L"deck.ppt") && !files::is_supported_image(L"show.pps") &&
			                   !files::is_supported_image(L"plan.vsd"),
			               L"a document with only an embedded preview is not listed, selected or converted as a photo");
			std::error_code error;
			const auto root = system_fixtures::fixture_folder(L"iw30-eligibility-tests");
			std::filesystem::create_directories(root / L"folder.jpg", error);
			const auto photo = root / L"photo.jpg";
			std::ofstream(photo) << "photo";
			reporter.check(files::is_editable_image(photo), L"a writable image file is eligible for Edit");
			reporter.check(!files::is_editable_image(root / L"folder.jpg") &&
			                   !files::is_editable_image(root / L"missing.jpg"),
			               L"image-named folders and missing files are not editable photos");
			std::filesystem::permissions(photo, std::filesystem::perms::owner_read,
			                             std::filesystem::perm_options::replace, error);
			reporter.check(!error && !files::is_editable_image(photo), L"a read-only photo is not editable");
			std::filesystem::permissions(photo, std::filesystem::perms::owner_all,
			                             std::filesystem::perm_options::replace, error);
			std::filesystem::remove_all(root, error);
		}

		void test_selection_model(Reporter& reporter)
		{
			reporter.section(L"ui::SelectionModel");
			ui::SelectionModel selection;

			selection.reset(5);
			reporter.check(selection.size() == 0, L"reset clears the selection");
			reporter.check(selection.focus() == 0, L"reset focuses the first item when non-empty");

			selection.click(2, false, false);
			reporter.check(selection.size() == 1 && selection.contains(2) && selection.focus() == 2,
			               L"plain click selects a single item and focuses it");

			selection.click(4, true, false);
			reporter.check(selection.size() == 2 && selection.contains(4), L"ctrl+click adds to the selection");

			selection.click(2, true, false);
			reporter.check(selection.size() == 1 && !selection.contains(2) && selection.contains(4),
			               L"ctrl+click on a selected item toggles it off");

			selection.reset(10);
			selection.click(2, false, false);
			selection.click(5, false, true);
			reporter.check(selection.size() == 4 && selection.contains(2) && selection.contains(5) &&
			                   !selection.contains(1) && !selection.contains(6),
			               L"shift+click selects an inclusive range from the anchor");
			reporter.check(selection.focus() == 5, L"shift+click moves focus to the clicked item");

			selection.click(8, true, false);
			selection.click(6, true, true);
			reporter.check(selection.size() == 7 && selection.contains(6) && selection.contains(7) &&
			                   selection.contains(8) && selection.contains(2),
			               L"ctrl+shift+click adds a range without discarding the existing selection");

			selection.reset(4);
			selection.select_all();
			reporter.check(selection.size() == 4, L"select_all selects every item");
			selection.clear();
			reporter.check(selection.size() == 0, L"clear empties the selection");

			selection.reset(4);
			reporter.check(selection.move_focus(1) == 1 && selection.focus() == 1 && selection.size() == 1,
			               L"move_focus advances focus and collapses to a single selection");
			reporter.check(selection.move_focus(-5) == 0, L"move_focus clamps at the first item");
			reporter.check(selection.move_focus(10) == 3, L"move_focus clamps at the last item");

			selection.reset(10);
			selection.click(3, false, false);
			selection.navigate(6, false, true);
			reporter.check(selection.size() == 4 && selection.contains(3) && selection.contains(6),
			               L"shift navigation extends the range from the anchor");
			selection.navigate(1, false, false);
			reporter.check(selection.size() == 1 && selection.contains(1),
			               L"plain navigation collapses to a single item");

			selection.reset(6);
			selection.compare_select(2, false);
			selection.compare_select(4, true);
			reporter.check(selection.focus() == 2 && selection.secondary() == 4 && selection.size() == 2,
			               L"comparison selection retains one primary and one secondary item");
			selection.compare_select(5, true);
			reporter.check(selection.focus() == 2 && selection.secondary() == 5 && selection.size() == 2,
			               L"selecting another secondary replaces the previous secondary");
			selection.compare_select(1, false);
			reporter.check(selection.focus() == 1 && selection.secondary() == -1 && selection.size() == 1,
			               L"selecting a new primary clears the secondary item");
		}

		void test_marquee(Reporter& reporter)
		{
			reporter.section(L"ui::SelectionModel marquee");
			const std::vector items{make_item(0, {0, 0, 50, 50}), make_item(1, {60, 0, 50, 50}),
			                        make_item(2, {0, 60, 50, 50})};

			ui::SelectionModel selection;
			selection.reset(3);
			selection.begin_marquee(false);
			selection.marquee(items, {0, 0, 55, 55});
			reporter.check(selection.size() == 1 && selection.contains(0),
			               L"a marquee selects only intersecting items");
			selection.marquee(items, {0, 0, 200, 200});
			reporter.check(selection.size() == 3, L"an enlarged marquee re-evaluates from scratch");

			selection.reset(3);
			selection.click(2, false, false);
			selection.begin_marquee(true);
			selection.marquee(items, {0, 0, 55, 55});
			reporter.check(selection.size() == 2 && selection.contains(0) && selection.contains(2),
			               L"an additive marquee preserves the prior selection");
		}

		void test_collection_state(Reporter& reporter)
		{
			reporter.section(L"CollectionState");
			CollectionState state;
			state.set_items({{L"folder", files::ItemKind::folder},
			                 {L"b.jpg", files::ItemKind::image},
			                 {L"a.txt", files::ItemKind::document},
			                 {L"a.jpg", files::ItemKind::image}});
			reporter.check(state.items().size() == 4 && state.photo_count() == 2,
			               L"collection state retains all items and counts images");
			reporter.check(state.visible_items().size() == 4 && !state.photos_only(),
			               L"the default view includes non-photo files, including audio and video");
			state.set_photos_only(true);
			reporter.check(state.visible_items().size() == 2 && state.visible_items()[0].path == L"a.jpg",
			               L"the photos-only projection follows the selected sort order");
			state.set_photos_only(false);
			reporter.check(state.visible_items().size() == 4 &&
			                   state.visible_items()[0].kind == files::ItemKind::folder,
			               L"clearing the filter reveals all items while keeping folders first");
			state.set_sort_field(files::SortField::dimensions);
			reporter.check(state.set_dimensions(L"a.jpg", 640, 480) && state.set_dimensions(L"b.jpg", 320, 240) &&
			                   !state.set_dimensions(L"b.jpg", 320, 240),
			               L"deferred dimensions are recorded once per change");
			state.resort();
			const auto& sorted = state.visible_items();
			reporter
				.check(sorted.size() == 4 && sorted[0].kind == files::ItemKind::folder && sorted[1].path == L"b.jpg" &&
			               sorted[2].path == L"a.jpg" && sorted[2].width == 640 && sorted[3].path == L"a.txt",
			           L"a dimensions sort reorders the photos once deferred dimensions arrive, each type together");
		}

		void test_navigation_history(Reporter& reporter)
		{
			reporter.section(L"NavigationHistory");
			NavigationHistory history;
			reporter.check(!history.can_go_back() && !history.can_go_forward(),
			               L"an empty history offers neither direction");

			history.visit(system_fixtures::fixture_path(LR"(C:\a)"));
			history.visit(system_fixtures::fixture_path(LR"(C:\b)"));
			history.visit(system_fixtures::fixture_path(LR"(C:\c)"));
			reporter.check(history.size() == 3 && history.can_go_back() && !history.can_go_forward(),
			               L"visiting folders builds a back stack with nothing ahead");

			history.visit(system_fixtures::fixture_path(LR"(C:\c)"));
			reporter.check(history.size() == 3, L"revisiting the current folder does not grow the stack");
			if constexpr (::core::case_insensitive_path_identity)
			{
				history.visit(system_fixtures::fixture_path(LR"(C:\C)"));
				reporter.check(history.size() == 3, L"a case-different repeat of the current folder is ignored");
			}

			const auto back = history.go(-1);
			reporter.check(back && paths::equal(*back, system_fixtures::fixture_path(LR"(C:\b)")) &&
			                   history.can_go_forward(),
			               L"going back returns the previous folder and opens a forward branch");

			history.visit(system_fixtures::fixture_path(LR"(C:\d)"));
			reporter.check(history.size() == 3 && !history.can_go_forward(),
			               L"visiting from mid-history discards the forward branch");

			reporter.check(!history.go(1) && history.size() == 3,
			               L"going forward past the end is refused without disturbing the stack");

			history.go(-1);
			history.rollback();
			reporter.check(paths::equal(history.current(), system_fixtures::fixture_path(LR"(C:\d)")),
			               L"rollback restores the cursor when the target could not be opened");

			history.forget(system_fixtures::fixture_path(LR"(C:\d)"));
			reporter.check(history.size() == 2 &&
			                   !paths::equal(history.current(), system_fixtures::fixture_path(LR"(C:\d)")),
			               L"forgetting a folder removes it and keeps the cursor in range");
		}

		void test_parent_folder(Reporter& reporter)
		{
			using system_fixtures::fixture_path;
			reporter.section(L"parent_folder");
			const auto root = fixture_path(LR"(C:\)").root_path();
			reporter.check(!parent_folder({}), L"an empty path has no parent");
			reporter.check(!parent_folder(root), L"a drive root has no parent folder");
			const auto parent = parent_folder(root / L"a" / L"b");
			reporter.check(parent && paths::equal(*parent, root / L"a"), L"a nested folder reports its parent");
			const auto top = parent_folder(root / L"a");
			reporter.check(top && paths::equal(*top, root), L"a top-level folder reports the drive root");
			// Where names ignore case, the dropped file names its folder in another case.
			const auto dropped = paths::outside_folder({fixture_path(::core::case_insensitive_path_identity
			                                                             ? LR"(c:\Photos\a.jpg)"
			                                                             : LR"(C:\Photos\a.jpg)"),
			                                            fixture_path(LR"(C:\Other\b.jpg)"),
			                                            fixture_path(LR"(C:\photos\sub\c.jpg)")},
			                                           fixture_path(LR"(C:\Photos)"));
			reporter.check(dropped.size() == 2 && paths::equal(dropped[0], fixture_path(LR"(C:\Other\b.jpg)")) &&
			                   paths::equal(dropped[1], fixture_path(LR"(C:\photos\sub\c.jpg)")),
			               L"a drop keeps only files from other folders, comparing the folder as the system names it");
		}

		void test_geometry(Reporter& reporter)
		{
			reporter.section(L"ui::Rect geometry");
			constexpr app::recti rect{10, 20, 30, 40};
			reporter.check(rect.bottom() == 60, L"right/bottom derive from origin and extent");
			reporter.check(rect.contains({39, 59}), L"contains includes the top-left and last interior pixel");
			reporter.check(!rect.contains({9, 20}), L"contains excludes the exclusive right/bottom edge");

			constexpr app::recti a{0, 0, 10, 10};
			constexpr app::recti overlapping{5, 5, 10, 10};
			constexpr app::recti separate{20, 20, 5, 5};
			constexpr app::recti touching{10, 0, 5, 10};
			reporter.check(a.intersects(overlapping), L"overlapping rectangles intersect");
			reporter.check(!a.intersects(separate), L"disjoint rectangles do not intersect");
			reporter.check(!a.intersects(touching), L"edge-adjacent rectangles do not intersect");

			ui::HorizontalScroll horizontal;
			horizontal.layout({10, 20, 200, 40}, 500, 400);
			reporter.check(horizontal.visible() && horizontal.offset == 300 && horizontal.track.y == 48,
			               L"horizontal scrolling clamps its offset and places the track at the bottom");
			horizontal.set_thumb_position(horizontal.track.x);
			reporter.check(horizontal.offset == 0, L"horizontal thumb movement updates the content offset");
		}

		void test_collage_layout(Reporter& reporter)
		{
			reporter.section(L"ui::layout_collage");
			constexpr app::recti canvas{10, 20, 800, 600};

			reporter.check(ui::layout_collage(canvas, {}).empty(), L"an empty cell list produces no rectangles");
			reporter.check(ui::layout_collage({0, 0, 0, 0}, {{4, 3}, {4, 3}}).empty(),
			               L"an empty canvas produces no rectangles");

			const auto single = ui::layout_collage(canvas, {{4, 3}});
			reporter.check(single.size() == 1 && rect_equals(single.front(), canvas),
			               L"a single cell takes the whole canvas");

			const auto pair = ui::layout_collage(canvas, {{4, 3}, {4, 3}});
			reporter.check(pair.size() == 2 && pair[0].x == canvas.x && pair[0].right() == pair[1].x &&
			                   pair[1].right() == canvas.right(),
			               L"a wide canvas splits vertically with no gap or overlap");
			reporter.check(pair[0].width > pair[1].width, L"the cell nearest the canvas aspect takes the larger share");

			// Every cell must be non-empty, inside the canvas, and disjoint from the others.
			std::vector<app::sizei> dimensions;
			for (size_t count = 2; count <= 30; ++count)
			{
				while (dimensions.size() < count)
					dimensions.push_back(dimensions.size() % 3 == 0 ? app::sizei{3, 4} : app::sizei{4, 3});
				const auto cells = ui::layout_collage(canvas, dimensions);
				if (cells.size() != (std::min)(count, size_t{24}))
				{
					reporter.check(false, L"the cell count is capped at twenty-four");
					continue;
				}
				std::int64_t area = 0;
				bool contained = true;
				bool disjoint = true;
				for (size_t index = 0; index < cells.size(); ++index)
				{
					const app::recti cell = cells[index];
					contained = contained && !cell.is_empty() && cell.x >= canvas.x && cell.y >= canvas.y &&
					            cell.right() <= canvas.right() && cell.bottom() <= canvas.bottom();
					area += static_cast<std::int64_t>(cell.width) * cell.height;
					for (size_t other = index + 1; other < cells.size(); ++other)
						disjoint = disjoint && !cell.intersects(cells[other]);
				}
				reporter.check(contained, L"every collage cell is non-empty and inside the canvas");
				reporter.check(disjoint, L"collage cells never overlap");
				reporter.check(area == static_cast<std::int64_t>(canvas.width) * canvas.height,
				               L"collage cells tile the canvas exactly");
			}

			// One pixel per cell is the point where the recursive split runs out of room.
			const auto degenerate = ui::layout_collage({0, 0, 3, 1}, {{1, 1}, {1, 1}, {1, 1}, {1, 1}});
			reporter.check(degenerate.size() == 4 && std::ranges::none_of(degenerate, &app::recti::is_empty),
			               L"a canvas narrower than the cell count still yields non-empty cells");
		}

		void test_flex_layout(Reporter& reporter)
		{
			reporter.section(L"ui::FlexBox layout");

			ui::Element row;
			row.style.axis = ui::Axis::row;
			row.style.gap = 10;
			ui::Element fixed;
			fixed.id = 0;
			fixed.style.basis = 50;
			ui::Element flexible;
			flexible.id = 1;
			flexible.style.basis = 50;
			flexible.style.grow = 1;
			row.children = {fixed, flexible};
			ui::FlexBox::arrange(row, {0, 0, 200, 100});
			reporter.check(rect_equals(row.children[0].bounds, {0, 0, 50, 100}),
			               L"a non-growing child keeps its basis width");
			reporter.check(row.children[1].bounds.x == 60 && row.children[1].bounds.width == 140,
			               L"a growing child absorbs remaining space after the gap");

			ui::Element column;
			column.style.axis = ui::Axis::column;
			column.style.padding = 5;
			ui::Element first;
			first.intrinsic.height = 30;
			ui::Element second;
			second.intrinsic.height = 30;
			column.children = {first, second};
			ui::FlexBox::arrange(column, {0, 0, 100, 200});
			reporter.check(rect_equals(column.children[0].bounds, {5, 5, 90, 30}),
			               L"column layout honours padding and intrinsic height");
			reporter.check(column.children[1].bounds.y == 35, L"column children stack below one another");

			ui::Element wrap;
			wrap.style.wrap = true;
			wrap.style.gap = 10;
			ui::Element tile;
			tile.style.basis = 60;
			tile.intrinsic.height = 40;
			wrap.children = {tile, tile, tile};
			ui::FlexBox::arrange(wrap, {0, 0, 150, 1000});
			reporter.check(wrap.children[0].bounds.y == 0 && wrap.children[1].bounds.x == 70,
			               L"tiles flow horizontally until the row is full");
			reporter.check(wrap.children[2].bounds.x == 0 && wrap.children[2].bounds.y == 50,
			               L"an overflowing tile wraps to the next line");

			ui::Element list;
			list.style.padding = 4;
			list.style.gap = 2;
			list.children = {ui::Element{}, ui::Element{}, ui::Element{}};
			const app::sizei listSize = ui::FlexBox::arrange_list(list, {0, 0, 100, 500}, 20);
			reporter.check(listSize.height == 72, L"arrange_list reports padded, gapped content height");
			reporter.check(list.children[0].bounds.y == 4 && list.children[0].bounds.height == 20,
			               L"list rows use the requested row height");

			ui::Element parent;
			parent.id = 9;
			parent.bounds = {0, 0, 100, 100};
			parent.children = {make_item(5, {10, 10, 20, 20})};
			const ui::Element* childHit = ui::FlexBox::hit_test(parent, {15, 15});
			reporter.check(childHit && childHit->id == 5, L"hit_test returns the topmost child under the point");
			const ui::Element* parentHit = ui::FlexBox::hit_test(parent, {50, 50});
			reporter.check(parentHit && parentHit->id == 9, L"hit_test falls back to the container");
			reporter.check(ui::FlexBox::hit_test(parent, {200, 200}) == nullptr,
			               L"hit_test misses points outside the container");
		}

		void test_vertical_scroll(Reporter& reporter)
		{
			reporter.section(L"ui::VerticalScroll");
			ui::VerticalScroll scroll;

			scroll.layout({0, 0, 100, 200}, 200, 0);
			reporter.check(!scroll.visible() && scroll.maximum() == 0,
			               L"content that fits the viewport hides the scrollbar");

			scroll.layout({0, 0, 100, 100}, 300, 0);
			reporter.check(scroll.visible() && scroll.maximum() == 200,
			               L"overflowing content exposes a scrollbar with the correct range");
			reporter.check(scroll.viewport({0, 0, 100, 100}).width == 88,
			               L"a visible scrollbar reserves track width from the viewport");
			reporter.check(scroll.scroll_by(50) && scroll.offset == 50, L"scroll_by advances within range");
			reporter.check(scroll.scroll_by(1000) && scroll.offset == 200, L"scroll_by clamps to the maximum");
			reporter.check(!scroll.scroll_by(10), L"scroll_by reports no change at the maximum");
			reporter.check(scroll.scroll_by(-500) && scroll.offset == 0, L"scroll_by clamps to the minimum");
			reporter.check(!scroll.scroll_by(-10), L"scroll_by reports no change at the minimum");

			scroll.layout({0, 0, 100, 100}, 300, 0);
			scroll.set_thumb_position(1000);
			reporter.check(scroll.offset == 200, L"dragging the thumb past the end pins to the maximum");
			scroll.set_thumb_position(-50);
			reporter.check(scroll.offset == 0, L"dragging the thumb before the start pins to the minimum");

			scroll.layout({0, 0, 20, 10}, 100, 0);
			reporter.check(scroll.thumb.height <= scroll.track.height,
			               L"a vertical thumb remains inside a very short track");
			scroll.layout({0, 0, 200, 400}, 4000, 0, ui::scale_metric(12, 192), ui::scale_metric(28, 192));
			reporter.check(scroll.track.width == 24 && scroll.thumb.height == 56,
			               L"a vertical scrollbar honors scaled thickness and minimum thumb metrics");
			ui::HorizontalScroll horizontal;
			horizontal.layout({0, 0, 10, 20}, 100, 0);
			reporter.check(horizontal.thumb.width <= horizontal.track.width,
			               L"a horizontal thumb remains inside a very narrow track");
			horizontal.layout({0, 0, 400, 200}, 4000, 0, ui::scale_metric(12, 192), ui::scale_metric(28, 192));
			reporter.check(horizontal.track.height == 24 && horizontal.thumb.width == 56,
			               L"a horizontal scrollbar honors scaled thickness and minimum thumb metrics");
		}

		void test_zoom_model(Reporter& reporter)
		{
			reporter.section(L"ui::ZoomModel");
			ui::ZoomModel zoom;
			zoom.set_source({1600, 1200});
			const app::recti viewport{0, 0, 800, 600};
			reporter.check(std::abs(zoom.fit_scale(viewport) - 0.5) < 1e-9, L"fit scale contains a large image");
			reporter.check(rect_equals(zoom.destination(viewport), viewport),
			               L"a fitted image is centered in its viewport");

			const app::pointi anchor{200, 150};
			zoom.set_explicit(1.0, viewport, anchor);
			const app::recti anchored = zoom.destination(viewport);
			reporter.check(anchored.x == -200 && anchored.y == -150,
			               L"explicit zoom keeps the anchored source point fixed");

			zoom.pan_by(viewport, 10000, 10000);
			const app::recti firstEdge = zoom.destination(viewport);
			reporter.check(firstEdge.x == 0 && firstEdge.y == 0, L"panning clamps at the first image edges");
			zoom.pan_by(viewport, -10000, -10000);
			const app::recti lastEdge = zoom.destination(viewport);
			reporter.check(lastEdge.right() == viewport.right() && lastEdge.bottom() == viewport.bottom(),
			               L"panning clamps at the last image edges");
			reporter.check(ui::ZoomModel::accelerated_pan_offset(60, 120) == 90 &&
			                   ui::ZoomModel::accelerated_pan_offset(-60, 120) == -90,
			               L"drag panning accelerates symmetrically with distance from its origin");
			reporter.check(ui::ZoomModel::accelerated_pan_offset(240, 120) == 720,
			               L"a longer pointer drag covers substantially more image distance");

			zoom.set_fit();
			zoom.step(1, viewport, {400, 300});
			reporter.check(!zoom.is_fit() && std::abs(zoom.effective_scale(viewport) - 0.67) < 1e-9,
			               L"stepping in uses the next fixed ladder stop above Fit");
			zoom.step(-1, viewport, {400, 300});
			reporter.check(zoom.is_fit(), L"stepping out across the fit scale lands on Fit");
			zoom.step(-1, viewport, {400, 300});
			reporter.check(zoom.is_fit(), L"Fit is the floor for stepped zoom");

			ui::ZoomModel nearStop;
			nearStop.set_source({2500, 1875});
			nearStop.step(1, viewport, {400, 300});
			reporter.check(std::abs(nearStop.effective_scale(viewport) - 0.5) < 1e-9,
			               L"a fixed stop barely above Fit gives way to it: from 32% the next step is 50%, not 33%");

			ui::ZoomModel smallImage;
			smallImage.set_source({100, 50});
			reporter.check(std::abs(smallImage.fit_scale(viewport) - 1.0) < 1e-9,
			               L"Fit does not enlarge a small image");
			smallImage.set_enlarge(true);
			smallImage.step(1, viewport, {400, 300});
			reporter.check(std::abs(smallImage.fit_scale(viewport) - 8.0) < 1e-9 &&
			                   smallImage.effective_scale(viewport) > 8.0,
			               L"another screen's Fit fills it with a small image, and stepping in goes on from there");

			zoom.set_source({1600, 1200});
			zoom.set_explicit(0.75, viewport, {400, 300});
			zoom.carry_to_source({400, 300}, viewport);
			reporter.check(!zoom.is_fit() && zoom.is_effectively_fit(viewport) &&
			                   std::abs(zoom.effective_scale(viewport) - 1.0) < 1e-9,
			               L"a carried scale below the next image's Fit is remembered while that image is fitted");
			zoom.carry_to_source({1600, 1200}, viewport);
			reporter.check(std::abs(zoom.effective_scale(viewport) - 0.75) < 1e-9,
			               L"the carried scale resumes on the next image large enough to use it");
			zoom.carry_to_source({400, 300}, viewport);
			zoom.set_explicit(0.5, viewport, {400, 300});
			reporter.check(!zoom.is_effectively_fit(viewport) && std::abs(zoom.effective_scale(viewport) - 0.5) < 1e-9,
			               L"an explicitly chosen scale below Fit remains reachable");
		}

		void test_other_screen(Reporter& reporter)
		{
			reporter.section(L"Other screen media transitions and empty state");
			EmptyHost host;
			RecordingFrame owner(host);
			OtherScreen other;
			const core::recti monitor{1920, 0, 3840, 1080};
			reporter.check(other.show(owner, monitor), L"the presentation opens on the other monitor");
			const core::recti client{0, 0, 1920, 1080};
			const auto draw = [&]
			{
				::ui::test::recording_draw_context dc(client);
				other.on_window_paint(dc);
				return dc.textures;
			};
			const auto empty = draw();
			reporter.check(empty.size() == 1 && !empty.front().bounds.is_empty() &&
			                   client.intersection(empty.front().bounds) == empty.front().bounds &&
			                   empty.front().bounds.width() < client.width() / 2,
			               L"an empty presentation shows a compact application icon, not a blank screen");

			for (const auto& [size, still] : std::array<std::pair<core::sizei, bool>, 5>{{{{1600, 1000}, true},
			                                                                              {{1000, 1600}, true},
			                                                                              {{1920, 1080}, false},
			                                                                              {{1080, 1920}, false},
			                                                                              {{1600, 1000}, true}}})
			{
				auto picture = std::make_shared<core::surface>();
				reporter.check(picture->alloc(size, core::pixel_format::bgra8) != nullptr,
				               L"the next presentation picture is allocated");
				other.present(picture, still);
				const auto drawn = draw();
				reporter.check(drawn.size() == 1 && !drawn.front().bounds.is_empty() &&
				                   client.intersection(drawn.front().bounds) == drawn.front().bounds,
				               L"each photo and video replaces the icon and fits the existing monitor");
				if (drawn.empty()) continue;
				const auto bounds = drawn.front().bounds;
				reporter.check(bounds.width() == client.width() || bounds.height() == client.height(),
				               L"the fitted picture fills one dimension of the screen");
				reporter.check(std::abs(static_cast<double>(bounds.width()) * size.cy -
				                        static_cast<double>(bounds.height()) * size.cx) <= size.cx + size.cy,
				               L"switching media preserves the new picture's aspect ratio");
				reporter.check(std::abs(bounds.center().x - client.center().x) <= 1 &&
				                   std::abs(bounds.center().y - client.center().y) <= 1,
				               L"the new picture remains centered on the other screen");
			}
			other.present(nullptr);
			const auto cleared = draw();
			reporter.check(cleared.size() == 1 && !empty.empty() && cleared.front().bounds == empty.front().bounds,
			               L"clearing the selection restores the same application icon");

			const auto makePicture = [&](const core::sizei size)
			{
				auto picture = std::make_shared<core::surface>();
				reporter.check(picture->alloc(size, core::pixel_format::bgra8) != nullptr,
				               L"the gesture's presentation picture is allocated");
				return picture;
			};
			const auto landscape = makePicture({4000, 2500});
			const auto portrait = makePicture({1000, 1600});
			auto* frame = owner.children.empty() ? nullptr : RecordingFrame::of(owner.children.back());
			reporter.check(frame != nullptr, L"the presentation frame records pointer capture");
			if (!frame) return;
			const ::platform::pointer_event pointer{.loc = {960, 540}, .button = ::platform::pointer_button::left};

			other.present(landscape, true);
			other.on_pointer_down(pointer);
			other.present(landscape, true);
			reporter.check(frame->captured && other.zoomed_in(),
			               L"presenting the same photo does not interrupt held inspect zoom");
			other.present(portrait, true);
			reporter.check(!frame->captured && !other.zoomed_in(),
			               L"a replacement photo ends temporary inspect zoom and releases capture");
			other.on_pointer_up(pointer);
			const auto replaced = draw();
			reporter.check(replaced.size() == 1 && replaced.front().bounds == core::recti{622, 0, 1297, 1080},
			               L"releasing inspect after a photo change cannot restore the old photo's source geometry");

			other.present(landscape, true);
			other.on_double_click(pointer);
			other.on_pointer_down(pointer);
			reporter.check(frame->captured && other.zoomed_in(), L"a magnified photo starts a captured pan");
			other.present(portrait, true);
			const auto beforeMove = draw();
			other.on_pointer_move({.loc = {1200, 700}});
			other.on_pointer_up(pointer);
			const auto afterMove = draw();
			reporter
				.check(!frame->captured && beforeMove.size() == 1 && afterMove.size() == 1 &&
			               beforeMove.front().bounds == afterMove.front().bounds &&
			               afterMove.front().bounds.width() == 1000 && afterMove.front().bounds.height() == 1600,
			           L"a replacement cancels panning without losing the durable zoom or reviving its old geometry");

			for (const auto& next : std::array<::core::const_surface_ptr, 2>{portrait, nullptr})
			{
				other.hide();
				reporter.check(other.show(owner, monitor), L"the presentation reopens for another transition");
				frame = RecordingFrame::of(owner.children.back());
				if (!frame) return;
				other.present(landscape, true);
				if (other.zoomed_in()) other.on_double_click(pointer);
				other.on_pointer_down(pointer);
				other.present(next, false);
				reporter.check(!frame->captured, L"switching from inspect to a video or empty state releases capture");
				other.on_pointer_up(pointer);
				other.present(landscape, true);
				const auto resumed = draw();
				reporter
					.check(!other.zoomed_in() && resumed.size() == 1 &&
				               resumed.front().bounds == core::recti{96, 0, 1824, 1080},
				           L"returning to a photo never carries temporary inspect zoom across video or empty states");
			}
		}

		void test_loading_model(Reporter& reporter)
		{
			reporter.section(L"ui::LoadingModel");
			ui::LoadingModel loading;
			loading.begin(7, 800, 600, true);
			reporter.check(loading.phase() == ui::LoadingModel::Phase::placeholder && loading.needs_more(),
			               L"a shaped placeholder retains the requested resolution need");
			loading.seed_thumbnail(160, 120);
			reporter.check(loading.phase() == ui::LoadingModel::Phase::thumbnail && loading.provisional(),
			               L"a thumbnail improves the placeholder but remains provisional");
			reporter.check(!loading.apply(6, ui::LoadingModel::Phase::source, 800, 600),
			               L"a stale generation cannot publish pixels");
			reporter.check(!loading.apply(7, ui::LoadingModel::Phase::placeholder, 1600, 1200),
			               L"a lower phase cannot replace a better representation");
			reporter.check(loading.apply(7, ui::LoadingModel::Phase::source, 800, 600) && !loading.needs_more() &&
			                   !loading.provisional(),
			               L"an adequate source decode settles the requested need");
			reporter.check(!loading.apply(7, ui::LoadingModel::Phase::source, 400, 300),
			               L"a smaller same-phase result cannot move quality backwards");
			reporter.check(!loading.apply(7, ui::LoadingModel::Phase::source, 1200, 500),
			               L"a wider but shorter same-phase result cannot move quality backwards");

			loading.begin(8, 1600, 1200, false);
			reporter.check(loading.fail(8, ui::LoadingModel::Failure::unreadable) &&
			                   loading.failure() == ui::LoadingModel::Failure::unreadable && loading.needs_more(),
			               L"failure is visible without dropping the outstanding need");
			reporter.check(!loading.fail(7, ui::LoadingModel::Failure::unsupported),
			               L"a stale failure cannot replace current state");
			loading.begin(9, 800, 600, false);
			loading.cap_need_to_source(100, 50);
			reporter.check(loading.apply(9, ui::LoadingModel::Phase::source, 100, 50) && !loading.provisional(),
			               L"a full small source settles a larger viewport request");
			loading.begin(10, 520, 590, false);
			loading.cap_need_to_source(8000, 100);
			reporter.check(loading.apply(10, ui::LoadingModel::Phase::source, 2000, 25) && !loading.provisional(),
			               L"a quarter decode of a wide panorama settles its fitted extent, not the box height");
			loading.begin(11, 1600, 900, false);
			loading.cap_need_to_source(4000, 3000);
			reporter.check(loading.apply(11, ui::LoadingModel::Phase::source, 1000, 750) && loading.provisional(),
			               L"a decode smaller than the fitted extent still asks for more");
			reporter.check(loading.apply(11, ui::LoadingModel::Phase::source, 2000, 1500) && !loading.provisional(),
			               L"a half decode of a 4:3 photo settles a 16:9 viewport");
		}

		void test_image_resampler(Reporter& reporter)
		{
			reporter.section(L"ui::resample_bgra");
			const std::vector<std::uint32_t> source{0xff000000, 0xff000004, 0xff000008, 0xff00000c,
			                                        0xff000010, 0xff000014, 0xff000018, 0xff00001c};
			const auto exact = ui::resample_bgra(source, {4, 2}, {0, 0, 4, 2}, {4, 2});
			reporter.check(exact == source, L"one-to-one sampling reproduces source pixels bitwise");
			const auto reduced = ui::resample_bgra(source, {4, 2}, {0, 0, 4, 2}, {2, 1});
			reporter.check(reduced.size() == 2 && reduced[0] == 0xff00000a && reduced[1] == 0xff000012,
			               L"integer downscaling area-averages each source block");
			const auto enlarged = ui::resample_bgra(source, {4, 2}, {1, 0, 1, 1}, {4, 4});
			reporter.check(enlarged.size() == 16 &&
			                   std::ranges::all_of(enlarged, [](const auto pixel) { return pixel == 0xff000004; }),
			               L"high magnification preserves exact source pixels");
			const auto edge = ui::resample_bgra(source, {4, 2}, {3.5, 1.5, 2, 2}, {3, 3});
			reporter.check(edge.size() == 9, L"a source rectangle at the image edge is safely clamped");
			const std::vector<std::uint32_t> corners{0xff000000, 0xff0000ff, 0xff00ff00, 0xffff0000};
			const auto interpolated = ui::resample_bgra(corners, {2, 2}, {0, 0, 2, 2}, {3, 3});
			reporter.check(interpolated.size() == 9, L"fractional enlargement produces the requested extent");
			reporter.check(interpolated.size() == 9 && interpolated[4] == 0xff404040,
			               L"fractional enlargement bilinearly interpolates all channels");

			ui::ResampleWorkspace workspace;
			const auto first = ui::resample_bgra(source, {4, 2}, {0, 0, 4, 2}, {4, 2}, workspace);
			const auto* allocation = first.data();
			const auto second = ui::resample_bgra(source, {4, 2}, {0, 0, 4, 2}, {4, 2}, workspace);
			reporter.check(std::ranges::equal(second, source), L"a retained workspace preserves exact sampling");
			reporter.check(second.data() == allocation, L"a retained workspace reuses its pixel allocation");

			std::vector<std::uint32_t> cacheSource(256 * 256, 0xff123456);
			ui::ResampleCache cache;
			const auto cachedFirst = cache.resample(cacheSource, {256, 256}, {0, 0, 256, 256}, {256, 256}, 1);
			const auto cachedSecond = cache.resample(cacheSource, {256, 256}, {0, 0, 256, 256}, {256, 256}, 1);
			reporter.check(cache.hit_count() == 1 && cachedFirst.data() == cachedSecond.data(),
			               L"a repeated large resample is served from the bounded cache");
			cache.resample(cacheSource, {256, 256}, {0, 0, 256, 256}, {255, 256}, 1);
			reporter.check(cache.hit_count() == 1, L"a changed destination invalidates the cached resample key");
			cache.resample(cacheSource, {256, 256}, {0, 0, 256, 256}, {256, 256}, 2);
			reporter.check(cache.hit_count() == 1, L"a changed image generation cannot reuse stale cached pixels");
		}

		void test_pixel_blending(Reporter& reporter)
		{
			reporter.section(L"ui pixel blending");
			std::vector<std::uint32_t> source{0xff000000, 0xffffffff, 0xff123456, 0xffabcdef, 0xff010203, 0xff102030,
			                                  0xff8090a0, 0xfffedcba, 0xff333333, 0xff777777, 0xff2468ac};
			auto scalar = source;
			ui::blend_constant_bgra(scalar, color{37, 149, 231, 173}, ui::PixelBackend::scalar);
			auto sse2 = source;
			ui::blend_constant_bgra(sse2, color{37, 149, 231, 173}, ui::PixelBackend::sse2);
			reporter.check(sse2 == scalar, L"SSE2 constant-alpha blending matches the scalar reference");
			if (imaging::has_avx2())
			{
				auto avx2 = source;
				ui::blend_constant_bgra(avx2, color{37, 149, 231, 173}, ui::PixelBackend::avx2);
				reporter.check(avx2 == scalar, L"AVX2 constant-alpha blending matches the scalar reference");
			}

			const std::vector<std::uint32_t> first{0xff000000, 0xffffffff, 0xff123456, 0xffabcdef,
			                                       0xff010203, 0xff102030, 0xff8090a0, 0xfffedcba,
			                                       0xff333333, 0xff777777, 0xff2468ac};
			const std::vector<std::uint32_t> second(first.rbegin(), first.rend());
			std::vector<std::uint32_t> scalarInterpolation(first.size());
			ui::interpolate_bgra(first, second, scalarInterpolation, 93, ui::PixelBackend::scalar);
			std::vector<std::uint32_t> sse2Interpolation(first.size());
			ui::interpolate_bgra(first, second, sse2Interpolation, 93, ui::PixelBackend::sse2);
			reporter.check(sse2Interpolation == scalarInterpolation,
			               L"SSE2 row interpolation matches the scalar reference");
			if (imaging::has_avx2())
			{
				std::vector<std::uint32_t> avx2Interpolation(first.size());
				ui::interpolate_bgra(first, second, avx2Interpolation, 93, ui::PixelBackend::avx2);
				reporter.check(avx2Interpolation == scalarInterpolation,
				               L"AVX2 row interpolation matches the scalar reference");
			}
		}

		void test_folder_scan(Reporter& reporter)
		{
			reporter.section(L"files::scan_folder / read_metadata");
			std::error_code error;
			const auto root = system_fixtures::fixture_folder(L"iw30-tests");
			std::filesystem::remove_all(root, error);
			std::filesystem::create_directories(root, error);
			if (error)
			{
				reporter.check(false, L"test folder could be created");
				return;
			}

			const auto write = [&root](const wchar_t* name, const std::string& content)
			{
				std::ofstream stream(root / name, std::ios::binary);
				stream.write(content.data(), static_cast<std::streamsize>(content.size()));
			};
			write(L"img1.jpg", "jpeg-bytes");
			write(L"img2.png", "png-bytes");
			write(L"IMG0.BMP", "bmp-bytes");
			write(L"notes.txt", "not an image");
			std::filesystem::create_directory(root / L"subfolder", error);

			const std::stop_source stop;
			size_t reportedImages = 0;
			const auto found = files::scan_folder(root, stop.get_token(), [&reportedImages](size_t, const size_t images)
			{ reportedImages = images; });
			reporter.check(found.size() == 3, L"scan_folder returns only supported image files");
			reporter.check(reportedImages == 3, L"scan_folder progress reports the final image count");

			const bool sorted = found.size() == 3 && found[0].filename() == L"IMG0.BMP" &&
			                    found[1].filename() == L"img1.jpg" && found[2].filename() == L"img2.png";
			reporter.check(sorted, L"scan_folder returns files sorted by filename");

			std::stop_source cancelled;
			cancelled.request_stop();
			reporter.check(files::scan_folder(root, cancelled.get_token()).empty(),
			               L"scan_folder honours a cancelled stop token");

			const auto metadata = files::read_metadata(root / L"img1.jpg");
			reporter.check(metadata.hasSize && metadata.size == 10, L"read_metadata returns the exact file size");
			reporter.check(metadata.hasModified, L"read_metadata returns a modified timestamp");

			std::filesystem::remove_all(root, error);
		}

		void test_folder_items(Reporter& reporter)
		{
			reporter.section(L"files::scan_folder_items / sort_items");
			std::error_code error;
			const auto root = system_fixtures::fixture_folder(L"iw30-item-tests");
			std::filesystem::remove_all(root, error);
			std::filesystem::create_directories(root / L"Folder", error);
			const auto write = [&root](const wchar_t* name, const std::string& content)
			{
				std::ofstream stream(root / name, std::ios::binary);
				stream.write(content.data(), static_cast<std::streamsize>(content.size()));
			};
			{
				// A 2x3 24bpp BMP written byte by byte, so the test does not depend on SDK struct layout.
				std::vector<std::uint8_t> file;
				const auto put16 = [&file](const std::uint32_t value)
				{
					file.push_back(static_cast<std::uint8_t>(value));
					file.push_back(static_cast<std::uint8_t>(value >> 8));
				};
				const auto put32 = [&put16](const std::uint32_t value)
				{
					put16(value);
					put16(value >> 16);
				};
				constexpr std::uint32_t headerBytes = 14 + 40;
				constexpr std::uint32_t pixelBytes = 24;
				put16(0x4d42);
				put32(headerBytes + pixelBytes);
				put16(0);
				put16(0);
				put32(headerBytes);
				put32(40);
				put32(2);
				put32(3);
				put16(1);
				put16(24);
				put32(0);
				put32(pixelBytes);
				put32(0);
				put32(0);
				put32(0);
				put32(0);
				file.resize(file.size() + pixelBytes);
				std::ofstream stream(root / L"photo.bmp", std::ios::binary);
				stream.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
			}
			write(L"notes.txt", "document");
			write(L"song.mp3", "audio-data");
			size_t imageCount = 0;
			const std::stop_source stop;
			const ::platform::thread_init init(::platform::thread_purpose::worker);
			auto items = files::scan_folder_items(root, stop.get_token(),
			                                      [&imageCount](size_t, const size_t images) { imageCount = images; });
			reporter.check(items.size() == 4 && imageCount == 1,
			               L"all immediate folders and files are returned while images are counted separately");
			reporter.check(items[0].kind == files::ItemKind::folder,
			               L"folders are grouped before files in the default name ordering");
			const auto photo = std::ranges::find(items, files::ItemKind::image, &files::FolderItem::kind);
			reporter.check(photo != items.end() && photo->width == 0 && photo->height == 0,
			               L"folder scanning defers image inspection to media workers");
			reporter.check(files::classify(L"movie.mp4") == files::ItemKind::video &&
			                   files::classify(L"song.mp3") == files::ItemKind::audio &&
			                   files::classify(L"notes.txt") == files::ItemKind::document,
			               L"common non-image file types are classified for visual treatment");
			files::sort_items(items, files::SortField::size);
			reporter.check(
				items.size() == 4 && items[0].kind == files::ItemKind::folder &&
					items[1].path.filename() == L"photo.bmp" && items[2].path.filename() == L"song.mp3" &&
					items[3].path.filename() == L"notes.txt",
				L"a size sort keeps each type together - folders, photos, sounds, documents - as Diffractor groups");
			files::sort_items(items, files::SortField::dimensions);
			reporter.check(items.front().kind == files::ItemKind::folder && items.size() == 4,
			               L"dimensions sorting remains stable while image dimensions are deferred");
			std::error_code scanError;
			reporter
				.check(files::scan_folder_items(root / L"missing", stop.get_token(), {}, &scanError).empty() &&
			               static_cast<bool>(scanError),
			           L"an unavailable folder reports an enumeration error rather than a successful empty listing");
			std::filesystem::remove_all(root, error);
		}

		void test_photo_metadata(Reporter& reporter)
		{
			reporter.section(L"files::read_metadata camera fields");
			std::error_code error;
			const auto root = system_fixtures::fixture_folder(L"iw30-metadata-tests");
			std::filesystem::create_directories(root, error);
			const auto photo = root / L"camera.jpg";
			const bool written = system_fixtures::write_exif_jpeg(photo);
			reporter.check(written, L"a JPEG with EXIF ASCII camera fields can be written");
			if (written)
			{
				const auto metadata = files::read_metadata(photo);
				reporter.check(metadata.camera == L"TestCam QA-9000",
				               L"EXIF ASCII Make and Model are read, without the padding cameras add");
				reporter.check(metadata.dateTaken == L"2025:07:14 10:20:30", L"EXIF ASCII DateTimeOriginal is read");
				reporter.check(files::expand_tokens(L"{camera}-{created}", metadata, photo, 1) ==
				                   L"TestCam QA-9000-2025-07-14",
				               L"rename tokens use the camera and capture date");
				reporter.check(files::read_colour_profile(photo).empty(),
				               L"a photo without a colour profile names none");

				// The same photo with Windows' own sRGB profile as its APP2 ICC_PROFILE segment.
				if (const auto srgb = orientation_fixtures::system_profile(L"sRGB Color Space Profile.icm");
				    !srgb.empty())
				{
					const auto plain = orientation_fixtures::read_bytes(photo);
					auto icc = orientation_fixtures::payload({"ICC_PROFILE\0\x01\x01", 14}, {});
					const auto profile = orientation_fixtures::read_bytes(srgb);
					icc.insert(icc.end(), profile.begin(), profile.end());
					std::vector<std::uint8_t> profiled{0xFF, 0xD8};
					orientation_fixtures::append_segment(profiled, 0xE2, icc);
					profiled.insert(profiled.end(), plain.begin() + 2, plain.end());
					const auto withProfile = root / L"profiled.jpg";
					reporter.check(orientation_fixtures::write_bytes(withProfile, profiled) &&
					                   files::read_colour_profile(withProfile) == L"sRGB IEC61966-2.1",
					               L"a photo's colour profile is named as the profile names itself");
				}
			}
			std::filesystem::remove_all(root, error);

			// What Windows' Explorer shows of a photo is listed beside its own only where it is another text, as
			// Diffractor lists it.
			files::Metadata windows;
			windows.title = L"Interstellar";
			windows.description = L"A poster\nof the film";
			windows.windowsTitle = L"Interstellar";
			windows.windowsSubject = L" A poster\r\nof the film ";
			reporter.check(files::windows_differences(windows).empty(),
			               L"Windows' same texts, with its line breaks and space, are no difference");
			windows.windowsSubject = L"BLU-RAY";
			windows.windowsComment = L"Seen in 2022";
			const auto differences = files::windows_differences(windows);
			reporter.check(differences.size() == 2 && differences[0].id == "windows_subject" &&
			                   differences[0].text == L"BLU-RAY" && differences[1].id == "windows_comment",
			               L"Windows' other subject and comment are listed, after the photo's own fields");
		}

		// No window: the panel's texts and title are pressed through the controllers it would give a pointer.
		class StackTestHost final : public ::ui::element_host
		{
		public:
			::ui::frame& frame() const override { return ::ui::no_frame(); }
			::ui::frame& owner() override { return ::ui::no_frame(); }
			void on_window_layout(render::measure_context&, core::sizei, bool) override {}
			void on_window_paint(render::draw_context&) override {}
			void track_menu(core::recti, const std::vector<::ui::command_ptr>&) override {}
			void controller_changed() override {}
			void invalidate_element(const ::ui::element&) override {}
			void invalidate(::ui::host_invalid) override {}
			::ui::controller_ptr controller_from_location(core::pointi, ::ui::hit_test_context&) override
			{
				return nullptr;
			}
		};

		// The description is text to read, as Diffractor's: a drag selects it, a click on an address in it opens it,
		// and a right-click offers the address opened or copied and the text selected. An address in the title is a
		// link of its own, and the title's menu copies it.
		void test_selection_stack_text(Reporter& reporter)
		{
			reporter.section(L"selection_stack text to read");
			files::Metadata md;
			md.title = L"Heat https://example.com/heat";
			md.description = L"Trailer https://example.com/trailer now";
			std::vector<std::string> opened;
			selection_stack::Actions actions;
			actions.openUrl = [&opened](const std::string& url)
			{
				opened.push_back(url);
			};
			actions.copyText = [](const std::string&) {};

			selection_stack::Input input;
			input.items.push_back({L"c:\\photos\\heat.jpg", files::ItemKind::image});
			input.metadata.push_back(&md);
			input.totalSelected = 1;
			const auto treeState = std::make_shared<::ui::property_tree_state>();
			const auto stack = selection_stack::build(input, actions, treeState);
			::ui::test::fake_draw_context dc({0, 0, 800, 2000});
			stack->layout(dc, {0, 0, 600, stack->measure(dc, 600).cy});
			stack->render(dc, {});

			::ui::selectable_text* text = nullptr;
			core::pointi textOffset;
			const std::function<void(::ui::element&, core::pointi)> find = [&](::ui::element& e, const core::pointi at)
			{
				if (text) return;
				if (e.element_content() == ::ui::content_kind::selectable_text)
				{
					text = static_cast<::ui::selectable_text*>(&e);
					textOffset = at;
					return;
				}
				e.visit_children([&](::ui::element& child) { find(child, at + e.children_offset()); });
			};
			find(*stack, {});
			reporter.check(text && text->links().size() == 1 && text->texts() == treeState->texts,
			               L"the description is text to select sharing the panel's selection, its address a link");
			if (!text || text->links().empty()) return;

			StackTestHost host;
			const auto press = [&](const core::pointi from, const core::pointi to)
			{
				::ui::hit_test_context ctx(from, {0, 0, 1000, 2000});
				const auto c = stack->controller_from_location(host, from, {}, ctx);
				if (!c) return;
				c->send_event(::ui::pointer_down_event{{.loc = from}});
				if (to != from) c->send_event(::ui::pointer_move_event{{.loc = to, .captured = true}});
				c->send_event(::ui::pointer_up_event{{.loc = to}});
			};
			const auto address = text->link_bounds().front().offset(textOffset).center();
			press(address, address);
			reporter.check(opened == std::vector<std::string>{"https://example.com/trailer"},
			               L"a click on the address opens it");
			const auto start = text->bounds.top_left() + textOffset + core::pointi{1, 4};
			press(start, start + core::pointi{55, 0});
			reporter.check(treeState->texts->focused && treeState->texts->selected_text() == "Trailer",
			               L"a drag selects what it passes over, and gives the text the keyboard");

			const auto names = [&](const core::pointi at)
			{
				std::vector<std::string> result;
				for (const auto& c : selection_stack::context_commands(*stack, at, {}, actions, {}))
					result.push_back(c ? c->text : std::string{});
				return result;
			};
			reporter.check(names(address) == std::vector<std::string>{"Open link", "Copy link address", "Select all"},
			               L"a right-click on the address offers to open it or copy it, and to select the text");

			const auto title = std::ranges::find_if(dc.texts, [](const auto& t)
			{ return t.text == "Heat https://example.com/heat"; });
			reporter.check(title != dc.texts.end(), L"the title is drawn whole");
			if (title == dc.texts.end()) return;
			const core::pointi onTitleAddress{title->clip.left + 10 * 8, title->clip.center().y};
			reporter.check(names(onTitleAddress) ==
			                   std::vector<std::string>{"Open link", "Copy link address", "Copy title"},
			               L"a right-click on the title's address offers it, and to copy the title");
			press(onTitleAddress, onTitleAddress);
			reporter.check(opened.size() == 2 && opened.back() == "https://example.com/heat",
			               L"a click on the title's address opens it");
		}

		void test_image_downsample(Reporter& reporter)
		{
			reporter.section(L"files::downsample_bgra_2x");
			const files::DecodedImage source{4,
			                                 2,
			                                 {0xff000000, 0xff000004, 0xff000008, 0xff00000c, 0xff000010, 0xff000014,
			                                  0xff000018, 0xff00001c}};
			const auto reduced = files::downsample_bgra_2x(source);
			reporter.check(reduced.width == 2 && reduced.height == 1, L"a 4 x 2 image becomes 2 x 1");
			reporter.check(reduced.pixels.size() == 2 && reduced.pixels[0] == 0xff00000a &&
			                   reduced.pixels[1] == 0xff000012,
			               L"each output pixel averages its four BGRA source pixels");

			const files::DecodedImage odd{3, 1, {0xff000000, 0xff000004, 0xff112233}};
			const auto oddReduced = files::downsample_bgra_2x(odd);
			reporter.check(oddReduced.width == 2 && oddReduced.height == 1,
			               L"odd dimensions retain the final edge pixel");
			reporter.check(oddReduced.pixels.size() == 2 && oddReduced.pixels[1] == 0xff112233,
			               L"an unpaired edge is replicated without changing its color");
		}

		void test_image_save_options(Reporter& reporter)
		{
			reporter.section(L"files image save options");
			reporter.check(std::wstring_view(files::image_save_extension(files::ImageSaveFormat::png)) == L".png" &&
			                   std::wstring_view(files::image_save_extension(files::ImageSaveFormat::jpeg)) == L".jpg",
			               L"save formats expose stable filename extensions");
			std::error_code error;
			const auto root = system_fixtures::fixture_folder(L"iw30-save-tests");
			std::filesystem::create_directories(root, error);
			std::ofstream(root / L"New 1.png", std::ios::binary).put('x');
			reporter.check(files::next_image_path(root, files::ImageSaveFormat::png).filename() == L"New 2.png",
			               L"new image naming skips existing files without overwriting them");
			const auto formats = files::writable_image_formats();
			reporter.check(!formats.empty(), L"at least one image encoder is available");
			const bool offersWebp = std::ranges::find(formats, files::ImageSaveFormat::webp) != formats.end();
			const files::DecodedImage image{2, 2, {0xffff0000, 0xff00ff00, 0xff0000ff, 0xffffffff}, 2, 2};
			const auto webp = root / L"export.webp";
			reporter.check(files::save_image(image, webp, files::ImageSaveFormat::webp, {100, true}) == offersWebp,
			               L"WebP export is offered exactly when its encoder can save");
			if (offersWebp)
				reporter.check(files::load_image(webp).pixels == image.pixels,
				               L"the offered lossless WebP decodes exactly");
			for (const auto format : formats)
			{
				const auto output = root / (std::wstring(L"encoded") + files::image_save_extension(format));
				reporter.check(files::save_image(image, output, format) &&
				                   std::filesystem::file_size(output, error) > 0,
				               L"each advertised format encodes a non-empty image file");
			}
			const auto occupied = root / L"occupied.png";
			std::ofstream(occupied, std::ios::binary) << "original";
			reporter.check(!files::save_image(image, occupied, files::ImageSaveFormat::png, {}, false),
			               L"a new-output save never overwrites an occupied destination");
			const auto read = [](const std::filesystem::path& path)
			{
				std::ifstream stream(path, std::ios::binary);
				return std::string(std::istreambuf_iterator<char>(stream), {});
			};
			reporter.check(read(occupied) == "original",
			               L"a refused image commit retains every original destination byte");
			reporter.check(!files::save_image({}, occupied, files::ImageSaveFormat::png) &&
			                   read(occupied) == "original",
			               L"an invalid image cannot truncate an existing destination");
			std::filesystem::create_directory(root / L"directory.png", error);
			reporter.check(!files::save_image(image, root / L"directory.png", files::ImageSaveFormat::png) &&
			                   std::filesystem::is_directory(root / L"directory.png"),
			               L"a failed image commit cannot replace a directory");
			reporter.check(std::ranges::none_of(std::filesystem::directory_iterator(root), [](const auto& entry)
			{ return entry.path().filename().wstring().starts_with(L".libdesktop-"); }),
			               L"failed image commits remove their incomplete temporary output");
			if (file_identities_known())
			{
				const auto approved = files::snapshot_file(occupied);
				std::filesystem::path recovery;
				reporter.check(approved &&
				                   files::save_image(image, occupied, files::ImageSaveFormat::png, {}, true, {},
				                                     approved, &recovery) &&
				                   files::load_image(occupied).pixels == image.pixels && read(recovery) == "original",
				               L"an explicitly approved edit publishes a complete image and keeps the original bytes");
				const auto snapshot = files::snapshot_file(occupied);
				reporter.check(snapshot && snapshot->exists && files::matches_snapshot(occupied, *snapshot),
				               L"a readable file has a matching identity snapshot");
				bool commitChecked = false;
				const auto originalBytes = read(occupied);
				reporter.check(!files::save_image(image, occupied, files::ImageSaveFormat::png, {}, true,
				                                  [&]
				{
					commitChecked = true;
					return false;
				}) && commitChecked &&
				                   read(occupied) == originalBytes,
				               L"a rejected final revalidation preserves the existing file after encoding");
			}
			else skip_without_identities(L"Approved image replacement");
			const auto absent = files::snapshot_file(root / L"appeared.png");
			reporter.check(absent && !absent->exists, L"a missing file has an explicit absent snapshot");
			reporter.check(!files::save_image(image, root / L"appeared.png", files::ImageSaveFormat::png, {}, false,
			                                  [&]
			{
				std::ofstream(root / L"appeared.png") << "unreviewed";
				return true;
			}) && read(root / L"appeared.png") == "unreviewed",
			               L"an output created at commit time is not overwritten");
			auto longFolder = root;
			// The legacy Windows path limit that files::native_path exists to escape.
			constexpr size_t legacyPathLimit = 260;
			while (longFolder.native().size() <= legacyPathLimit + 32)
				longFolder /= L"long-path-segment-0123456789abcdef0123456789";
			std::filesystem::create_directories(files::native_path(longFolder), error);
			const auto longOutput = longFolder / L"encoded.png";
			const bool longSaved = !error && files::save_image(image, longOutput, files::ImageSaveFormat::png);
			const auto longLoaded = longSaved ? files::load_image(longOutput) : files::DecodedImage{};
			reporter.check(!error, L"directories longer than MAX_PATH can be created");
			reporter.check(longSaved, L"WIC save supports paths longer than MAX_PATH");
			reporter.check(longLoaded.width == 2 && longLoaded.height == 2,
			               L"WIC decode supports paths longer than MAX_PATH");
			std::filesystem::remove_all(root, error);
		}

		tasks::TaskPlan make_plan(const std::vector<std::pair<std::wstring, std::wstring>>& rows)
		{
			tasks::TaskPlan plan;
			plan.generation = 1;
			for (const auto& [source, destination] : rows)
			{
				tasks::TaskRow row;
				row.source = system_fixtures::fixture_path(source);
				row.destination = system_fixtures::fixture_path(destination);
				plan.rows.push_back(std::move(row));
			}
			return plan;
		}

		// A pure Auto-rename generator, so plan tests never depend on the filesystem.
		tasks::UniqueFunction make_unique_names()
		{
			return [](const std::filesystem::path& proposed, const tasks::ExistsFunction& taken)
			{
				for (int number = 2; number < 64; ++number)
				{
					auto candidate = proposed.parent_path() / std::format(L"{} ({}){}", proposed.stem().wstring(),
					                                                      number, proposed.extension().wstring());
					if (!taken(candidate)) return candidate;
				}
				return std::filesystem::path{};
			};
		}

		void test_task_plan(Reporter& reporter)
		{
			reporter.section(L"tasks::TaskPlan collision policy");
			const auto unique = make_unique_names();
			const tasks::ExistsFunction nothingExists = [](const std::filesystem::path&)
			{
				return false;
			};
			const tasks::ExistsFunction oneExists = [](const std::filesystem::path& path)
			{
				return path.filename() == L"b.jpg";
			};

			auto plan = make_plan({{L"in\\a.jpg", L"out\\a.jpg"}, {L"in\\b.jpg", L"out\\b.jpg"}});
			tasks::resolve_collisions(plan, tasks::CollisionPolicy::block, nothingExists, unique);
			reporter.check(plan.can_run() && plan.count(tasks::RowState::ready) == 2 && plan.collisions == 0,
			               L"a plan with free destinations is ready to run");

			plan = make_plan({{L"in\\a.jpg", L"out\\a.jpg"}, {L"in\\b.jpg", L"out\\b.jpg"}});
			tasks::resolve_collisions(plan, tasks::CollisionPolicy::block, oneExists, unique);
			reporter.check(!plan.can_run() && plan.collisions == 1 && plan.rows[1].state == tasks::RowState::blocked,
			               L"Block run refuses a plan whose destination already exists, with a reason");

			plan = make_plan({{L"in\\a.jpg", L"out\\a.jpg"}, {L"in\\b.jpg", L"out\\b.jpg"}});
			tasks::resolve_collisions(plan, tasks::CollisionPolicy::skip, oneExists, unique);
			reporter.check(plan.can_run() && plan.skips == 1 && plan.rows[1].state == tasks::RowState::skipped,
			               L"Skip leaves the occupied destination alone and still allows Run");

			plan = make_plan({{L"in\\a.jpg", L"out\\a.jpg"}, {L"in\\b.jpg", L"out\\b.jpg"}});
			tasks::resolve_collisions(plan, tasks::CollisionPolicy::autoRename, oneExists, unique);
			reporter.check(plan.can_run() && plan.rows[1].destination.filename() == L"b (2).jpg" &&
			                   plan.rows[1].state == tasks::RowState::ready,
			               L"Auto-rename shows the free destination it chose in Review");

			plan = make_plan({{L"in\\a.jpg", L"out\\a.jpg"}, {L"in\\b.jpg", L"out\\b.jpg"}});
			tasks::resolve_collisions(plan, tasks::CollisionPolicy::replace, oneExists, unique);
			reporter.check(plan.can_run() && plan.replacements == 1 && plan.rows[1].change == L"Replace",
			               L"Replace identifies the overwritten destination in Review");

			plan = make_plan({{L"in\\a.jpg", L"out\\same.jpg"}, {L"in\\b.jpg", L"out\\same.jpg"}});
			tasks::resolve_collisions(plan, tasks::CollisionPolicy::autoRename, nothingExists, unique);
			reporter.check(plan.can_run() && plan.rows[1].destination.filename() == L"same (2).jpg",
			               L"a destination claimed twice within one plan is a collision Auto-rename resolves");

			for (const auto policy : {tasks::CollisionPolicy::block, tasks::CollisionPolicy::skip,
			                          tasks::CollisionPolicy::autoRename, tasks::CollisionPolicy::replace})
			{
				auto merged = make_plan({{L"in\\a.jpg", L"out\\same.jpg"}, {L"in\\b.jpg", L"out\\same.jpg"}});
				tasks::resolve_collisions(merged, policy, nothingExists, unique);
				reporter.check(tasks::duplicate_destination(merged).empty(),
				               L"no policy leaves two sources merged into one destination");
				const bool resolvable = policy == tasks::CollisionPolicy::autoRename ||
				                        policy == tasks::CollisionPolicy::skip;
				reporter.check(merged.can_run() == resolvable,
				               L"Block run and Replace refuse two rows claiming one name");
			}

			auto forced = make_plan({{L"in\\a.jpg", L"out\\same.jpg"}, {L"in\\b.jpg", L"out\\same.jpg"}});
			for (auto& row : forced.rows) row.state = tasks::RowState::ready;
			reporter.check(tasks::block_duplicate_destinations(forced) && !forced.can_run(),
			               L"a finished plan holding a merged destination is blocked whatever produced it");

			plan = make_plan({{L"in\\a.jpg", L"out\\a.jpg"}});
			tasks::resolve_collisions(plan, tasks::CollisionPolicy::skip,
			                          [](const std::filesystem::path&) { return true; }, unique);
			reporter.check(!plan.can_run() && plan.blockReason == L"Every item would be skipped.",
			               L"an all-skipped plan is blocked with a stated reason");

			plan = make_plan({});
			tasks::resolve_collisions(plan, tasks::CollisionPolicy::block, nothingExists, unique);
			reporter.check(!plan.can_run(), L"an empty plan cannot run");

			plan = make_plan({{L"in\\a.jpg", L""}});
			tasks::resolve_collisions(plan, tasks::CollisionPolicy::autoRename, nothingExists, unique);
			reporter.check(!plan.can_run() && plan.rows[0].state == tasks::RowState::blocked,
			               L"a row without a destination blocks the plan");

			plan = make_plan({{L"in\\a.jpg", L"out\\a.jpg"}, {L"in\\b.jpg", L"out\\b.jpg"}});
			plan.rows[0].state = tasks::RowState::blocked;
			plan.rows[0].change = L"Invalid source";
			plan.rows[0].detail = L"The source cannot be read.";
			tasks::resolve_collisions(plan, tasks::CollisionPolicy::replace, nothingExists, unique);
			reporter.check(!plan.can_run() && plan.rows[0].state == tasks::RowState::blocked &&
			                   plan.rows[0].change == L"Invalid source" &&
			                   plan.rows[0].detail == L"The source cannot be read.",
			               L"collision resolution preserves an analyzer's blocked row and its actionable reason");

			plan = make_plan({{L"in\\a.jpg", L"out\\a.jpg"}, {L"in\\b.jpg", L"out\\b.jpg"}});
			plan.rows[0].state = tasks::RowState::skipped;
			plan.rows[0].change = L"Already at destination";
			tasks::resolve_collisions(plan, tasks::CollisionPolicy::block, nothingExists, unique);
			reporter.check(plan.can_run() && plan.skips == 1 && plan.rows[0].state == tasks::RowState::skipped,
			               L"collision resolution never resurrects a reviewed no-op");

			plan = make_plan({{L"in\\a.jpg", L"out\\b.jpg"}});
			tasks::resolve_collisions(plan, tasks::CollisionPolicy::autoRename, oneExists,
			                          [](const std::filesystem::path& proposed, const tasks::ExistsFunction&)
			{ return proposed; });
			reporter.check(!plan.can_run() && plan.rows[0].state == tasks::RowState::blocked,
			               L"a faulty unique-name provider cannot approve an occupied destination");

			// Where names ignore case, the second destination differs from the first in case too.
			plan = make_plan(
				{{L"in\\a.jpg", L"out\\same.jpg"},
			     {L"in\\b.jpg", ::core::case_insensitive_path_identity ? L"OUT\\.\\same.jpg" : L"out\\.\\same.jpg"}});
			tasks::resolve_collisions(plan, tasks::CollisionPolicy::replace, nothingExists, unique);
			reporter.check(!plan.can_run() && plan.rows[1].state == tasks::RowState::blocked,
			               L"case and dot-segment aliases cannot claim one destination twice");

			const auto owner = std::make_shared<int>(1);
			const std::shared_ptr<const tasks::RenameReviewed> snapshot(owner,
			                                                            reinterpret_cast<const tasks::RenameReviewed*>(
																			owner.get()));
			plan.rows[0].context = snapshot;
			const auto refs_before_copy = snapshot.use_count();
			const auto copiedPlan = plan;
			const auto refs_after_copy = snapshot.use_count();
			reporter.check(tasks::row_context<tasks::RenameReviewed>(copiedPlan.rows[0].context) == snapshot &&
			                   !tasks::row_context<tasks::ConvertReviewed>(copiedPlan.rows[0].context) &&
			                   refs_after_copy == refs_before_copy + 1,
			               L"review and worker copies share the same typed immutable workflow snapshot");
		}

		void test_task_run_plan(Reporter& reporter)
		{
			reporter.section(L"tasks::run_plan");
			const auto ready_plan = [](const size_t count)
			{
				tasks::TaskPlan plan;
				for (size_t index = 0; index < count; ++index)
				{
					tasks::TaskRow row;
					row.source = system_fixtures::fixture_path(std::format(L"in\\{}.jpg", index));
					row.destination = system_fixtures::fixture_path(std::format(L"out\\{}.jpg", index));
					row.state = tasks::RowState::ready;
					plan.rows.push_back(std::move(row));
				}
				return plan;
			};

			// One malformed item fails one row: rows after the throw must still be attempted.
			auto plan = ready_plan(5);
			size_t acted = 0;
			const std::stop_source running;
			tasks::run_plan(plan, running.get_token(),
			                {{},
			                 [&acted](tasks::TaskRow& row)
			{
				++acted;
				if (row.source.filename() == L"1.jpg") throw std::runtime_error("bad file");
			},
			                 {}});
			reporter.check(acted == 5 && plan.count(tasks::RowState::success) == 4 &&
			                   plan.count(tasks::RowState::failed) == 1,
			               L"a row that throws fails alone and the following rows still run");
			reporter.check(plan.rows[1].detail == L"bad file", L"the failing row keeps its actionable error text");

			plan = ready_plan(5);
			std::stop_source cancelling;
			size_t completed = 0, reportedTotal = 0;
			tasks::run_plan(plan, cancelling.get_token(),
			                {{},
			                 [&cancelling](const tasks::TaskRow& row)
			{
				if (row.source.filename() == L"1.jpg") cancelling.request_stop();
			},
			                 [&completed, &reportedTotal](const size_t complete, const size_t total)
			{
				completed = complete;
				reportedTotal = total;
			}});
			reporter.check(plan.count(tasks::RowState::success) == 2 && plan.count(tasks::RowState::notRun) == 3,
			               L"cancel stops future rows and leaves them Not run, not Success");
			reporter.check(completed == 2 && reportedTotal == 5,
			               L"progress carries a completed position and a known total");

			plan = ready_plan(3);
			tasks::run_plan(plan, running.get_token(),
			                {[](const tasks::TaskRow& row) { return row.source.filename() != L"1.jpg"; },
			                 [](tasks::TaskRow&) {},
			                 {}});
			reporter.check(plan.rows[1].state == tasks::RowState::failed && !plan.rows[1].detail.empty() &&
			                   plan.rows[2].state == tasks::RowState::success,
			               L"a row that changed since Review is refused while independent rows continue");

			plan = ready_plan(2);
			plan.rows[0].state = tasks::RowState::skipped;
			tasks::run_plan(plan, running.get_token(), {{}, [](tasks::TaskRow&) {}, {}});
			reporter.check(plan.rows[0].state == tasks::RowState::skipped,
			               L"a skipped row keeps its reviewed outcome through a run");
			reporter.check(!tasks::summarize_results(plan).empty(), L"a finished run summarises its counts");

			plan = ready_plan(4);
			plan.rows[0].state = tasks::RowState::skipped;
			plan.rows[2].state = tasks::RowState::skipped;
			std::vector<size_t> activeRows;
			std::vector<size_t> completedRows;
			tasks::RunOptions observed;
			observed.act = [](tasks::TaskRow&) {};
			observed.rowProgress = [&activeRows, &completedRows](const size_t index, const tasks::TaskRow& item)
			{
				if (item.state == tasks::RowState::running) activeRows.push_back(index);
				else if (item.state == tasks::RowState::success) completedRows.push_back(index);
			};
			tasks::run_plan(plan, running.get_token(), observed);
			reporter.check(
				activeRows == std::vector<size_t>{1, 3} && completedRows == activeRows,
				L"row progress identifies actual reviewed indices even when skipped rows precede the current item");

			plan = ready_plan(3);
			observed.progress = [](size_t, size_t)
			{
				throw std::runtime_error("broken progress sink");
			};
			observed.rowProgress = [](size_t, const tasks::TaskRow&)
			{
				throw std::runtime_error("broken row sink");
			};
			bool reportedWithoutThrow = true;
			try
			{
				tasks::run_plan(plan, running.get_token(), observed);
			}
			catch (...)
			{
				reportedWithoutThrow = false;
			}
			reporter.check(reportedWithoutThrow && plan.count(tasks::RowState::success) == 3,
			               L"a throwing progress observer cannot abandon independent rows or their final outcomes");

			plan = ready_plan(1);
			tasks::run_plan(plan, running.get_token(), {});
			reporter.check(plan.rows[0].state == tasks::RowState::failed && !plan.rows[0].detail.empty(),
			               L"a missing operation is never reported as a successful write");

			plan = ready_plan(3);
			plan.rows[0].state = tasks::RowState::pending;
			plan.rows[1].state = tasks::RowState::blocked;
			plan.rows[1].change = L"Source not readable";
			tasks::run_plan(plan, running.get_token(),
			                {{}, [](tasks::TaskRow& item) { item.state = tasks::RowState::ready; }, {}});
			reporter
				.check(plan.count(tasks::RowState::notRun) == 1 && plan.count(tasks::RowState::failed) == 2 &&
			               tasks::summarize_results(plan).find(L"Source not readable") != std::wstring::npos,
			           L"every final row has an outcome even when input or an operation leaves an incomplete state");

			plan = ready_plan(4);
			std::stop_source finishCancel;
			int finalizations = 0;
			tasks::RunOptions finalizing;
			finalizing.act = [&finishCancel](const tasks::TaskRow& item)
			{
				if (item.source.filename() == L"1.jpg") finishCancel.request_stop();
			};
			finalizing.finish = [&finalizations](tasks::TaskPlan& result)
			{
				++finalizations;
				if (result.rows[2].state == tasks::RowState::notRun)
				{
					result.rows[2].state = tasks::RowState::failed;
					result.rows[2].detail = L"Could not restore the staged source.";
				}
			};
			tasks::run_plan(plan, finishCancel.get_token(), finalizing);
			reporter.check(finalizations == 1 && plan.count(tasks::RowState::success) == 2 &&
			                   plan.count(tasks::RowState::failed) == 1 && plan.count(tasks::RowState::notRun) == 1 &&
			                   tasks::summarize_results(plan).find(L"restore the staged source") != std::wstring::npos,
			               L"cancel finalization runs once before publishing and retains per-row recovery failures");

			plan = ready_plan(1);
			finalizing.act = [](tasks::TaskRow&) {};
			finalizing.finish = [](tasks::TaskPlan&)
			{
				throw std::runtime_error("staging cleanup failed");
			};
			tasks::run_plan(plan, running.get_token(), finalizing);
			reporter.check(
				plan.rows[0].state == tasks::RowState::success && !plan.completionError.empty() &&
					tasks::summarize_results(plan).find(L"staging cleanup failed") != std::wstring::npos,
				L"an unexpected finalization exception preserves actual row results and reports its completion error");

			plan = ready_plan(1);
			plan.rows[0].state = tasks::RowState::notRun;
			plan.rows[0].detail = L"The staged source needs attention at its recovery path.";
			reporter.check(
				tasks::summarize_results(plan).find(plan.rows[0].detail) != std::wstring::npos,
				L"Not run recovery details remain visible in the summary when no failed-row error takes precedence");
		}

		void test_task_runner(Reporter& reporter)
		{
			reporter.section(L"tasks::TaskRunner");
			std::vector<core::move_only_function<void()>> background;
			std::vector<core::move_only_function<void()>> ui;
			::platform::executor executor;
			executor.background = [&background](core::move_only_function<void()> work)
			{
				background.push_back(std::move(work));
				return true;
			};
			executor.foreground = [&ui](core::move_only_function<void()> work)
			{
				ui.push_back(std::move(work));
				return true;
			};
			const auto drain = [](std::vector<core::move_only_function<void()>>& queue)
			{
				std::vector<core::move_only_function<void()>> batch;
				batch.swap(queue);
				for (auto& work : batch) work();
			};

			tasks::TaskRunner runner(executor);
			int analyzed = 0;
			runner.analyzed = [&analyzed](const tasks::TaskPlan&)
			{
				++analyzed;
			};

			runner.analyze([](const std::stop_token&, const tasks::ProgressFunction&)
			{
				tasks::TaskPlan plan;
				return plan;
			});
			reporter.check(runner.busy() && runner.phase() == tasks::TaskRunner::Phase::analyzing,
			               L"an analysis in flight reports the analyzing phase");
			drain(background);
			drain(ui);
			reporter.check(analyzed == 1 && !runner.busy(), L"a completed analysis returns the runner to idle");

			const auto generation = runner.generation();
			runner.analyze([](const std::stop_token&, const tasks::ProgressFunction&) { return tasks::TaskPlan{}; });
			runner.invalidate();
			drain(background);
			drain(ui);
			reporter.check(analyzed == 1, L"a completion carrying a stale generation is dropped, never merged");
			reporter.check(runner.generation() > generation && !runner.busy(),
			               L"invalidate bumps the generation and clears the phase");

			// Stopped and started again: the runner must still accept and complete work.
			runner.analyze([](const std::stop_token&, const tasks::ProgressFunction&) { return tasks::TaskPlan{}; });
			drain(background);
			drain(ui);
			reporter.check(analyzed == 2, L"a runner that was invalidated still processes later work");

			tasks::TaskPlan stale;
			stale.generation = 1;
			tasks::TaskRow row;
			row.destination = L"out\\a.jpg";
			row.state = tasks::RowState::ready;
			stale.rows.push_back(row);
			reporter.check(!runner.run(stale, {}), L"a run against a superseded plan is refused outright");

			auto current = stale;
			current.generation = runner.generation();
			int finished = 0;
			runner.finished = [&finished](const tasks::TaskPlan&)
			{
				++finished;
			};
			reporter.check(runner.run(current, {{}, [](tasks::TaskRow&) {}, {}}),
			               L"a run against the current generation is accepted");
			runner.cancel();
			drain(background);
			drain(ui);
			reporter.check(finished == 1, L"a cancelled run still reports its partial result instead of vanishing");

			tasks::TaskPlan blocked;
			blocked.blockReason = L"no destination";
			reporter.check(!runner.run(blocked, {}), L"a blocked plan cannot be run");

			current.generation = 0;
			reporter.check(!runner.run(current, {{}, [](tasks::TaskRow&) {}, {}}),
			               L"an unstamped plan cannot bypass the reviewed generation check");
			current.generation = runner.generation();
			reporter.check(runner.run(current, {{}, [](tasks::TaskRow&) {}, {}}) &&
			                   !runner.run(current, {{}, [](tasks::TaskRow&) {}, {}}) &&
			                   !runner.analyze([](const std::stop_token&, const tasks::ProgressFunction&)
			{ return tasks::TaskPlan{}; }),
			               L"reentrant Run and Analyze cannot replace an in-flight write");
			drain(background);
			drain(ui);

			tasks::TaskPlan cancelledAnalysis;
			runner.analyzed = [&cancelledAnalysis](tasks::TaskPlan plan)
			{
				cancelledAnalysis = std::move(plan);
			};
			bool beganCancelledAnalysis = false;
			runner.analyze([&beganCancelledAnalysis, row](const std::stop_token&, const tasks::ProgressFunction&)
			{
				beganCancelledAnalysis = true;
				tasks::TaskPlan plan;
				plan.rows.push_back(row);
				return plan;
			});
			runner.cancel();
			drain(background);
			drain(ui);
			reporter.check(
				!beganCancelledAnalysis && !cancelledAnalysis.can_run() && !runner.busy(),
				L"cancelling before analysis starts skips its scan and still completes with a non-runnable result");

			runner.analyze([row](const std::stop_token&, const tasks::ProgressFunction&)
			{
				tasks::TaskPlan plan;
				plan.rows.push_back(row);
				return plan;
			});
			drain(background);
			runner.cancel();
			drain(ui);
			reporter.check(!cancelledAnalysis.can_run() &&
			                   cancelledAnalysis.blockReason.find(L"cancelled") != std::wstring::npos,
			               L"cancel while an analysis completion is queued cannot enable Run on that partial review");

			int acceptedGeneration = 0, progressReports = 0;
			runner.analyzed = [&acceptedGeneration](tasks::TaskPlan plan)
			{
				acceptedGeneration = plan.rows.empty() ? 0 : plan.rows.front().tag;
			};
			runner.progress = [&progressReports](tasks::TaskRunner::Phase, size_t, size_t)
			{
				++progressReports;
			};
			runner.analyze([row](const std::stop_token&, const tasks::ProgressFunction& report) mutable
			{
				report(1, 1);
				tasks::TaskPlan plan;
				row.tag = 1;
				plan.rows.push_back(row);
				return plan;
			});
			drain(background);
			runner.invalidate();
			runner.analyze([row](const std::stop_token&, const tasks::ProgressFunction& report) mutable
			{
				report(1, 1);
				tasks::TaskPlan plan;
				row.tag = 2;
				plan.rows.push_back(row);
				return plan;
			});
			drain(background);
			drain(ui);
			reporter.check(acceptedGeneration == 2 && progressReports == 1 && !runner.busy(),
			               L"queued stale progress and completion cannot replace a newer review");

			int chained = 0;
			runner.analyzed = [&runner, &chained](const tasks::TaskPlan&)
			{
				if (++chained == 1)
					runner.analyze([](const std::stop_token&, const tasks::ProgressFunction&)
					{ return tasks::TaskPlan{}; });
			};
			runner.analyze([](const std::stop_token&, const tasks::ProgressFunction&) { return tasks::TaskPlan{}; });
			drain(background);
			drain(ui);
			drain(background);
			drain(ui);
			reporter.check(chained == 2 && !runner.busy(),
			               L"an analysis completion can schedule the next request without that request being retired");

			bool rejectWork = true;
			auto rejectingExecutor = executor;
			rejectingExecutor.background = [&rejectWork, &background](core::move_only_function<void()> work)
			{
				if (rejectWork) return false;
				background.push_back(std::move(work));
				return true;
			};
			tasks::TaskRunner restartable(rejectingExecutor);
			reporter.check(!restartable.analyze([](const std::stop_token&, const tasks::ProgressFunction&)
			{ return tasks::TaskPlan{}; }) &&
			                   !restartable.busy(),
			               L"a rejected work queue does not strand the runner in Analyzing");
			rejectWork = false;
			int resumed = 0;
			restartable.analyzed = [&resumed](const tasks::TaskPlan&)
			{
				++resumed;
			};
			restartable.analyze([](const std::stop_token&, const tasks::ProgressFunction&)
			{ return tasks::TaskPlan{}; });
			drain(background);
			drain(ui);
			reporter.check(resumed == 1 && !restartable.busy(),
			               L"the same runner can retry successfully after its queue refused a request");

			tasks::TaskRunner withoutForeground(::platform::executor{.background = executor.background});
			reporter.check(!withoutForeground.analyze([](const std::stop_token&, const tasks::ProgressFunction&)
			{ return tasks::TaskPlan{}; }) &&
			                   !withoutForeground.busy() && background.empty(),
			               L"an executor with nowhere to report runs no work rather than work whose result is lost");

			int postDestructionCallbacks = 0;
			{
				auto destroyed = std::make_unique<tasks::TaskRunner>(executor);
				destroyed->analyzed = [&postDestructionCallbacks](const tasks::TaskPlan&)
				{
					++postDestructionCallbacks;
				};
				destroyed->analyze([](const std::stop_token&, const tasks::ProgressFunction&)
				{ return tasks::TaskPlan{}; });
				drain(background);
			}
			drain(ui);
			reporter.check(postDestructionCallbacks == 0,
			               L"a completion queued before runner destruction never calls its dead owner");

			bool finalizedOnWorker = false, publishedFinalizedResult = false;
			tasks::RunOptions finishBeforePublish;
			finishBeforePublish.act = [](tasks::TaskRow&) {};
			finishBeforePublish.finish = [&finalizedOnWorker](tasks::TaskPlan& result)
			{
				finalizedOnWorker = true;
				result.rows.front().state = tasks::RowState::failed;
				result.rows.front().detail = L"Recovery failed";
			};
			runner.finished = [&finalizedOnWorker, &publishedFinalizedResult](const tasks::TaskPlan& result)
			{
				publishedFinalizedResult = finalizedOnWorker && result.rows.front().state == tasks::RowState::failed;
			};
			current.generation = runner.generation();
			runner.run(current, finishBeforePublish);
			drain(background);
			reporter.check(finalizedOnWorker && !publishedFinalizedResult,
			               L"staging finalization completes on the worker before a result is delivered to the UI");
			drain(ui);
			reporter.check(publishedFinalizedResult && !runner.busy(),
			               L"TaskRunner publishes the finalized recovery outcomes rather than a pre-cleanup snapshot");

			class TestView final : public TaskView
			{
			public:
				TestView(::ui::pane& pane, ::platform::executor value) : TaskView(pane, std::move(value)) {}
				std::wstring title() const override { return L"Test task"; }
				void change() { controls_changed(); }
				// A text control in the panel, and the field that edits it, which the view keeps.
				ui::TextField& add_field(const int id)
				{
					ui::Control control;
					control.id = id;
					control.kind = ui::ControlKind::text;
					panel_.add(std::move(control));
					return add_text_field(id, {});
				}
				bool is_attached() const { return attached(); }
				int focused_control() const { return panel_.focused_id(); }
				void focus_control(const int id) { panel_.focus(id); }
				void rebuild_for_test() { rebuild_controls(); }
				std::wstring cell(const tasks::TaskRow& row, const size_t column) const
				{
					return review_cell(row, column);
				}
				std::vector<ui::Control> controlsToBuild;
				bool confirmClose{true};
				bool automatic{true};
				std::wstring analysisProblem;
				std::wstring customSummary;
				std::wstring outcomeText;
				int prompts{};
				int analyses{};
				int actions{};
				bool controlsLocked{};
			protected:
				void build_controls() override
				{
					for (const auto& control : controlsToBuild) panel_.add(control);
				}
				bool auto_analyze() const override { return automatic; }
				std::wstring analysis_block_reason() const override { return analysisProblem; }
				std::wstring analysis_summary() const override
				{
					return customSummary.empty() ? TaskView::analysis_summary() : customSummary;
				}
				std::vector<Column> review_columns() const override { return {{L"Source"}, {L"Target"}, {L"Status"}}; }
				tasks::TaskRunner::AnalyzeFunction make_analyzer() override
				{
					return [revision = ++analyses](const std::stop_token&, const tasks::ProgressFunction& report)
					{
						tasks::TaskPlan plan;
						for (int index = 0; index < 2; ++index)
						{
							tasks::TaskRow item;
							item.source = std::format(L"in\\{}.jpg", index);
							item.destination = std::format(L"out\\{}.jpg", index);
							item.state = tasks::RowState::ready;
							item.tag = revision;
							plan.rows.push_back(std::move(item));
						}
						report(2, 2);
						return plan;
					};
				}
				tasks::RunOptions build_run_options() override
				{
					return {{},
					        [this](tasks::TaskRow& row)
					{
						++actions;
						row.change = outcomeText;
					},
					        {}};
				}
				void work_state_changed(const bool active) override { controlsLocked = active; }
				bool confirm_cancel_close() override
				{
					++prompts;
					return confirmClose;
				}
			};
			const auto command_of = [](const std::vector<CommandPtr>& commands, const std::string_view id)
			{
				const auto found = std::ranges::find_if(commands, [id](const CommandPtr& command)
				{ return command && command->id() == id; });
				return found == commands.end() ? CommandPtr{} : *found;
			};
			auto viewPane = make_task<TestView>(executor);
			auto& view = viewPane->host();
			int closedViews = 0;
			int completedViews = 0;
			tasks::TaskPlan completedViewPlan;
			std::wstring viewStatus;
			TaskView::Host host;
			host.closed = [&closedViews]
			{
				++closedViews;
			};
			host.status = [&viewStatus](std::wstring text)
			{
				viewStatus = std::move(text);
			};
			host.completed = [&completedViews, &completedViewPlan](const tasks::TaskPlan& plan)
			{
				++completedViews;
				completedViewPlan = plan;
			};
			view.attach(host);
			const auto viewCommands = view.commands();
			const auto run = command_of(viewCommands, "task_run");
			const auto runs = [&view, &run]
			{
				view.refresh_command_state();
				return run && run->enabled();
			};
			reporter.check(viewCommands.size() == 3 && viewCommands.back() == run &&
			                   command_of(viewCommands, "task_analyze") && command_of(viewCommands, "task_cancel"),
			               L"a task's commands are Analyze, Cancel and, last, Run");
			reporter.check(!view.plan().can_run() && !runs(),
			               L"a newly opened task cannot run an empty, unreviewed plan");
			view.analyze();
			reporter.check(view.busy() && !runs(),
			               L"Run is disabled throughout analysis, including before a worker starts");
			drain(background);
			view.change();
			drain(background);
			drain(ui);
			reporter.check(!view.busy() && view.plan().rows.front().tag == 2 && runs(),
			               L"a control change replaces a queued analysis result with the new generation");

			view.start_run();
			reporter.check(!view.dispose() && view.is_attached(),
			               L"a task cannot let go of its window while reviewed work is still active");
			view.confirmClose = false;
			reporter.check(view.controlsLocked && !view.request_close() && view.busy() && !view.closing(),
			               L"Keep running vetoes close and leaves the immutable running controls locked");
			view.confirmClose = true;
			reporter.check(!view.request_close() && closedViews == 0 && view.busy() && view.closing(),
			               L"Cancel operation defers closing until the worker reports its partial results");
			const int promptCount = view.prompts;
			reporter.check(!view.request_close() && view.prompts == promptCount,
			               L"repeated Close while cancellation is pending neither prompts again nor abandons the job");
			drain(background);
			drain(ui);
			reporter.check(closedViews == 1 && !view.busy() && !view.closing() && !view.controlsLocked &&
			                   view.plan().count(tasks::RowState::notRun) == 2 && view.actions == 0 &&
			                   viewStatus.find(L"2 not run") != std::wstring::npos,
			               L"cancel-and-close retains Not run outcomes and closes exactly once after completion");
			reporter.check(completedViews == 1 && completedViewPlan.count(tasks::RowState::notRun) == 2,
			               L"the host receives the complete partial outcome before cancellation closes the task");

			auto outcomeViewPane = make_task<TestView>(executor);
			auto& outcomeView = outcomeViewPane->host();
			outcomeView.outcomeText = L"Skipped because the destination appeared after Review";
			outcomeView.attach({});
			outcomeView.analyze();
			drain(background);
			drain(ui);
			outcomeView.start_run();
			drain(background);
			drain(ui);
			reporter.check(outcomeView.cell(outcomeView.plan().rows.front(), 2).find(outcomeView.outcomeText) !=
			                   std::wstring::npos,
			               L"the result column retains each row's workflow-specific outcome after processing");

			auto cancelViewPane = make_task<TestView>(executor);
			auto& cancelView = cancelViewPane->host();
			int cancelClosed = 0;
			TaskView::Host cancelHost;
			cancelHost.closed = [&cancelClosed]
			{
				++cancelClosed;
			};
			cancelView.attach(std::move(cancelHost));
			const auto installedCancel = command_of(cancelView.commands(), "task_cancel");
			const auto cancellable = [&cancelView, &installedCancel]
			{
				cancelView.refresh_command_state();
				return installedCancel && installedCancel->enabled() && installedCancel->command()->visible;
			};
			reporter.check(installedCancel && !cancellable(),
			               L"the idle task's Cancel command is disabled and hidden before analysis starts");
			cancelView.analyze();
			reporter.check(cancellable(), L"the same Cancel command enables for analysis without being made again");
			if (installedCancel) installedCancel->command()->invoke();
			drain(background);
			drain(ui);
			reporter.check(!cancelView.busy() && !cancelView.plan().can_run() && cancelClosed == 0,
			               L"toolbar cancellation stops analysis without closing the task");
			cancelView.analyze();
			drain(background);
			drain(ui);
			cancelView.start_run();
			reporter.check(cancellable(), L"the same Cancel command enables for a reviewed run");
			if (installedCancel) installedCancel->command()->invoke();
			drain(background);
			drain(ui);
			reporter
				.check(installedCancel && !cancellable() && cancelClosed == 0 && cancelView.actions == 0 &&
			               cancelView.plan().count(tasks::RowState::notRun) == 2,
			           L"toolbar cancellation retains Not run results in the open task and disables after completion");

			view.change();
			drain(background);
			drain(ui);
			view.start_run();
			view.change();
			drain(background);
			drain(ui);
			reporter
				.check(!view.busy() && view.plan().count(tasks::RowState::notRun) == 2 &&
			               viewStatus.find(L"Options changed") != std::wstring::npos,
			           L"a late native control change cancels future writes without discarding their partial results");

			rejectWork = true;
			auto refusedViewPane = make_task<TestView>(rejectingExecutor);
			auto& refusedView = refusedViewPane->host();
			refusedView.attach({});
			refusedView.analyze();
			reporter.check(!refusedView.busy() && !refusedView.plan().can_run(),
			               L"a task view whose worker queue rejects analysis does not stay permanently busy");
			rejectWork = false;
			refusedView.analyze();
			drain(background);
			drain(ui);
			reporter.check(!refusedView.busy() && refusedView.plan().can_run(),
			               L"the same task view can recover by analyzing again after dispatch failure");

			auto reentrantViewPane = make_task<TestView>(executor);
			auto& reentrantView = reentrantViewPane->host();
			bool changeFromStatus = true;
			TaskView::Host reentrantHost;
			reentrantHost.status = [&reentrantView, &changeFromStatus](const std::wstring& text)
			{
				if (text != L"Analyzing..." || !changeFromStatus) return;
				changeFromStatus = false;
				reentrantView.change();
			};
			reentrantView.attach(std::move(reentrantHost));
			reentrantView.analyze();
			drain(background);
			drain(ui);
			reporter.check(reentrantView.analyses == 1 && !reentrantView.busy() && reentrantView.plan().can_run(),
			               L"reentrant status callbacks cannot let an older Analyze clear or replace a newer request");

			auto earlyCancelViewPane = make_task<TestView>(executor);
			auto& earlyCancelView = earlyCancelViewPane->host();
			TaskView::Host earlyCancelHost;
			earlyCancelHost.status = [&earlyCancelView](const std::wstring& text)
			{
				if (text == L"Processing...") earlyCancelView.cancel();
			};
			earlyCancelView.attach(std::move(earlyCancelHost));
			earlyCancelView.analyze();
			drain(background);
			drain(ui);
			earlyCancelView.start_run();
			reporter.check(background.empty() && !earlyCancelView.busy() && earlyCancelView.actions == 0 &&
			                   earlyCancelView.plan().count(tasks::RowState::notRun) == 2,
			               L"Cancel from a reentrant start notification cannot be lost before the worker is submitted");

			auto explicitViewPane = make_task<TestView>(executor);
			auto& explicitView = explicitViewPane->host();
			explicitView.automatic = false;
			explicitView.attach({});
			explicitView.initialize();
			reporter.check(!explicitView.analyzes_automatically() && view.analyzes_automatically() &&
			                   background.empty() && explicitView.analyses == 0 && !explicitView.busy() &&
			                   !explicitView.plan().can_run(),
			               L"initializing an explicit-analysis task does not scan its folder trees");

			auto refreshingViewPane = make_task<TestView>(executor);
			auto& refreshingView = refreshingViewPane->host();
			bool preservedCompletion = false;
			TaskView::Host refreshingHost;
			refreshingHost.completed = [&refreshingView, &preservedCompletion](const tasks::TaskPlan& result)
			{
				refreshingView.change();
				preservedCompletion = result.count(tasks::RowState::success) == 2;
			};
			refreshingView.attach(std::move(refreshingHost));
			refreshingView.initialize();
			drain(background);
			drain(ui);
			refreshingView.start_run();
			drain(background);
			drain(ui);
			reporter.check(
				preservedCompletion && refreshingView.busy(),
				L"host refresh can start a new analysis without invalidating the completion reference or next request");
			drain(background);
			drain(ui);
			reporter.check(!refreshingView.busy() && refreshingView.plan().can_run(),
			               L"a host-triggered follow-up analysis remains runnable after the preceding run completes");

			auto nativeKeyViewPane = make_task<TestView>(executor);
			auto& nativeKeyView = nativeKeyViewPane->host();
			int escapedInputs = 0;
			TaskView::Host nativeKeyHost;
			nativeKeyHost.closed = [&escapedInputs]
			{
				++escapedInputs;
			};
			nativeKeyView.attach(std::move(nativeKeyHost));
			nativeKeyView.add_field(1);
			auto& keyField = nativeKeyView.add_field(2);
			nativeKeyView.add_field(3);
			TestControlHost keyHost;
			keyHost.tree.elements.push_back(keyField.control());
			::ui::input_manager keyInput(keyHost);
			keyField.control()->layout(keyHost.measureContext, {0, 0, 200, 24});
			keyInput.layout();
			keyInput.keyboard_focus(true);
			keyInput.focus(keyField.control());
			keyInput.key_down(::platform::key::tab, {});
			reporter.check(nativeKeyView.focused_control() == 3,
			               L"Tab from a text field advances from that field's actual control id");
			keyInput.key_down(::platform::key::tab, {.shift = true});
			reporter.check(nativeKeyView.focused_control() == 1,
			               L"Shift-Tab from a text field reverses drawn control focus");
			keyInput.key_down(::platform::key::escape, {});
			reporter.check(escapedInputs == 1, L"Escape inside a text field uses the task's guarded host close");
			// The field, and its edit, go with the task that keeps them.
			keyHost.tree.elements.clear();
			keyInput.detach();
			nativeKeyViewPane.reset();

			auto ownedViewPane = make_task<TestView>(executor);
			auto& ownedView = ownedViewPane->host();
			ownedView.attach({});
			const auto ownedPane = ownedViewPane->frame().id();
			reporter.check(ownedView.dispose() && !ownedView.is_attached() && ::ui::find_frame(ownedPane),
			               L"disposing an idle task lets go of its window, though its pane lasts as long as it does");
			ownedViewPane.reset();
			reporter.check(!::ui::find_frame(ownedPane), L"a task goes with its pane, which its owner keeps");

			auto externallyClosedPane = make_task<TestView>(executor);
			auto& externallyClosed = externallyClosedPane->host();
			externallyClosed.attach({});
			externallyClosed.on_window_destroy();
			reporter.check(!externallyClosed.is_attached() && !externallyClosed.busy(),
			               L"a task whose window goes lets go of it without disposal");

			auto eligibleViewPane = make_task<TestView>(executor);
			auto& eligibleView = eligibleViewPane->host();
			eligibleView.analysisProblem = L"Choose both folders.";
			std::wstring eligibilityStatus;
			TaskView::Host eligibilityHost;
			eligibilityHost.status = [&eligibilityStatus](std::wstring text)
			{
				eligibilityStatus = std::move(text);
			};
			eligibleView.attach(std::move(eligibilityHost));
			const auto analysisCommand = command_of(eligibleView.commands(), "task_analyze");
			eligibleView.refresh_command_state();
			reporter.check(analysisCommand && !analysisCommand->enabled() &&
			                   analysisCommand->command()->disabled_reason == "Choose both folders.",
			               L"analysis eligibility disables its toolbar command with the same actionable reason");
			eligibleView.analyze();
			reporter.check(background.empty() && eligibleView.analyses == 0 && !eligibleView.busy() &&
			                   eligibleView.plan().blockReason == L"Choose both folders.",
			               L"direct Analyze cannot bypass workflow eligibility or leave a previously runnable plan");
			eligibleView.analysisProblem.clear();
			eligibleView.customSummary = L"2 copies, 0 deletions, 0 ignored";
			eligibleView.analyze();
			drain(background);
			drain(ui);
			reporter.check(eligibleView.plan().can_run() && eligibilityStatus == eligibleView.customSummary,
			               L"completed analysis presents the workflow-specific action summary");

			auto rebuiltViewPane = make_task<TestView>(executor);
			auto& rebuiltView = rebuiltViewPane->host();
			ui::Control rebuiltControl;
			rebuiltControl.id = 42;
			rebuiltControl.kind = ui::ControlKind::checkBox;
			rebuiltView.controlsToBuild.push_back(rebuiltControl);
			rebuiltView.attach({});
			rebuiltView.focus_control(42);
			rebuiltView.rebuild_for_test();
			reporter.check(rebuiltView.focused_control() == 42,
			               L"workflow control rebuilds preserve keyboard focus on the same still-enabled control");
			rebuiltView.controlsToBuild.front().enabled = false;
			rebuiltView.rebuild_for_test();
			reporter.check(rebuiltView.focused_control() == 0,
			               L"rebuilding a disabled control does not leave stale keyboard focus");
		}

		void test_file_services(Reporter& reporter)
		{
			reporter.section(L"files sidecars, unique names, and transfers");
			std::error_code error;
			const auto root = system_fixtures::fixture_folder(L"iw30-task-tests");
			std::filesystem::remove_all(root, error);
			std::filesystem::create_directories(root, error);
			const auto write = [&root](const std::wstring& name, const std::string& content)
			{
				std::ofstream stream(root / name, std::ios::binary);
				stream.write(content.data(), static_cast<std::streamsize>(content.size()));
			};

			write(L"photo.jpg", "primary");
			write(L"photo.xmp", "sidecar");
			write(L"photo.jpg.thm", "thumb");
			write(L"other.xmp", "unrelated");
			const auto sidecars = files::sidecar_paths(root / L"photo.jpg");
			reporter.check(sidecars.size() == 2, L"sidecar_paths finds only companions that exist");
			reporter.check(std::ranges::any_of(sidecars, [](const std::filesystem::path& path)
			{ return path.filename() == L"photo.xmp"; }) &&
			                   std::ranges::any_of(sidecars, [](const std::filesystem::path& path)
			{ return path.filename() == L"photo.jpg.thm"; }),
			               L"both the stem and the full-name sidecar conventions are recognised");
			reporter.check(files::sidecar_paths(root / L"missing.jpg").empty(),
			               L"a primary with no companions has no sidecars");

			reporter.check(files::unique_destination(root / L"free.jpg") == root / L"free.jpg",
			               L"unique_destination returns a free proposal unchanged");
			const auto renamed = files::unique_destination(root / L"photo.jpg");
			reporter.check(renamed.filename() == L"photo (2).jpg" && !std::filesystem::exists(renamed, error),
			               L"unique_destination never returns an existing path");
			write(L"photo (2).jpg", "taken");
			reporter.check(files::unique_destination(root / L"photo.jpg").filename() == L"photo (3).jpg",
			               L"unique_destination keeps counting past occupied names");
			reporter.check(files::unique_destination(root / L"free.jpg", [](const std::filesystem::path&)
			{ return true; }).empty(),
			               L"unique_destination is bounded and gives up rather than looping");

			reporter.check(!files::copy_file_to(root / L"photo.jpg", root / L"sub" / L"copied.jpg", false),
			               L"copy creates a missing destination folder");
			reporter.check(std::filesystem::exists(root / L"sub" / L"copied.jpg", error) &&
			                   std::filesystem::exists(root / L"photo.jpg", error),
			               L"copy keeps every source file");
			reporter.check(files::copy_file_to(root / L"photo.jpg", root / L"sub" / L"copied.jpg", false) ==
			                   std::errc::file_exists,
			               L"copy refuses an existing destination unless overwrite was asked for");
			const auto replacedCopy = files::copy_file_to(root / L"photo.jpg", root / L"sub" / L"copied.jpg", true);
			if (file_identities_known())
				reporter.check(!replacedCopy,
				               std::format(L"explicit copy replacement (error {})", replacedCopy.value()).c_str());
			else skip_without_identities(L"Explicit copy replacement");
			reporter.check(!files::move_file_to(root / L"sub" / L"copied.jpg", root / L"sub" / L"moved.jpg", false) &&
			                   !std::filesystem::exists(root / L"sub" / L"copied.jpg", error),
			               L"move removes the source after a successful move");
			reporter.check(files::move_file_to(root / L"photo.jpg", root / L"sub" / L"moved.jpg", false) ==
			                   std::errc::file_exists,
			               L"move refuses an existing destination unless overwrite was asked for");
			reporter.check(std::filesystem::exists(root / L"photo.jpg", error),
			               L"a refused move leaves the source where it was");
			const auto read = [](const std::filesystem::path& path)
			{
				std::ifstream stream(path, std::ios::binary);
				return std::string(std::istreambuf_iterator<char>(stream), {});
			};
			const auto blockedSource = root / L"blocked-read.txt";
			const auto blockedDestination = root / L"blocked-move.txt";
			write(L"blocked-read.txt", "blocked");
			const auto blockedHandle = ::platform::open_file(desktop::file_path(blockedSource),
			                                                 ::platform::file_open_mode::read);
			const auto blockedMove = files::move_file_to(blockedSource, blockedDestination, false);
			std::error_code blockedProbe;
			const bool blockedPublished = std::filesystem::exists(blockedDestination, blockedProbe);
			if (system_fixtures::held_files_are_exclusive())
				reporter.check(blockedHandle && blockedMove && !blockedPublished && !blockedProbe &&
				                   read(blockedSource) == "blocked",
				               L"a move blocked by a live read handle fails without publishing a copied destination");
			else
				reporter.check(blockedHandle && !blockedMove && blockedPublished &&
				                   read(blockedDestination) == "blocked" &&
				                   !std::filesystem::exists(blockedSource, blockedProbe),
				               L"a file another reader holds open moves whole, as the system allows");
			write(L"replace.txt", "unchanged");
			reporter.check(files::copy_file_to(root / L"missing.txt", root / L"replace.txt", true) &&
			                   read(root / L"replace.txt") == "unchanged",
			               L"a failed replacement copy leaves the existing destination intact");
			reporter.check(files::move_file_to(root / L"missing.txt", root / L"replace.txt", true) &&
			                   read(root / L"replace.txt") == "unchanged",
			               L"a failed replacement move leaves the existing destination intact");
			reporter.check(files::copy_file_to(root / L"photo.jpg", root / L"photo.jpg", true) &&
			                   read(root / L"photo.jpg") == "primary",
			               L"copy cannot replace its own source");
			std::filesystem::create_directory(root / L"folder", error);
			std::ofstream(root / L"folder" / L"child.txt") << "child";
			reporter.check(!files::move_file_to(root / L"folder", root / L"renamed-folder", false) &&
			                   read(root / L"renamed-folder" / L"child.txt") == "child",
			               L"directory renames retain their complete contents");
			reporter.check(std::ranges::none_of(std::filesystem::directory_iterator(root), [](const auto& entry)
			{ return entry.path().filename().wstring().starts_with(L".libdesktop-"); }),
			               L"failed transfers remove their incomplete temporary output");

			std::filesystem::remove_all(root, error);
		}

		void test_rename_tokens(Reporter& reporter)
		{
			reporter.section(L"files::expand_tokens");
			files::Metadata metadata;
			metadata.dateTaken = L"2019:07:04 21:05:09";
			metadata.camera = L"Canon EOS";
			const auto path = system_fixtures::fixture_path(L"C:\\trip\\Italy\\DSC_0042.JPG");

			reporter.check(files::expand_tokens(L"file-###", metadata, path, 7) == L"file-007",
			               L"a run of # is the zero-padded sequence at its own width");
			reporter.check(files::expand_tokens(L"#", metadata, path, 12) == L"12",
			               L"a sequence wider than its field is not truncated");
			reporter.check(files::expand_tokens(L"{created}-##", metadata, path, 3) == L"2019-07-04-03",
			               L"{created} expands the capture date");
			reporter.check(files::expand_tokens(L"{year}-{month}-###", metadata, path, 1) == L"2019-07-001",
			               L"{year} and {month} expand independently");
			reporter.check(files::expand_tokens(L"{name}", metadata, path, 1) == L"DSC_0042",
			               L"{name} is the original name without its extension");
			reporter.check(files::expand_tokens(L"{folder}-{camera}", metadata, path, 1) == L"Italy-Canon EOS",
			               L"folder and metadata tokens expand");
			reporter.check(files::expand_tokens(L"{unknown}x", metadata, path, 1) == L"x",
			               L"an unknown token expands to nothing rather than to itself");
			reporter.check(files::expand_tokens(L"a{b", metadata, path, 1) == L"a{b",
			               L"an unterminated token is literal text");
			files::Metadata undated;
			reporter.check(files::expand_tokens(L"{year}", undated, path, 1).empty(),
			               L"a date token with no known date expands to nothing");
		}

		void test_convert_sizing(Reporter& reporter)
		{
			reporter.section(L"Convert maximum dimension");
			reporter.check(limited_output_size(4000, 3000, 0).width == 4000,
			               L"no limit leaves the photo at its own size");
			reporter.check(limited_output_size(800, 600, 1920).width == 800 &&
			                   limited_output_size(800, 600, 1920).height == 600,
			               L"a photo already inside the limit is never enlarged");
			const auto reduced = limited_output_size(4000, 3000, 1000);
			reporter.check(reduced.width == 1000 && reduced.height == 750,
			               L"the longest side meets the limit and the aspect ratio is preserved");
			const auto portrait = limited_output_size(3000, 4000, 1000);
			reporter.check(portrait.width == 750 && portrait.height == 1000,
			               L"the limit applies to whichever side is longest");
			const auto extreme = limited_output_size(10000, 3, 100);
			reporter.check(extreme.width == 100 && extreme.height == 1,
			               L"an extreme aspect ratio still yields at least one pixel");

			reporter.section(L"Convert reviewed execution");
			if (!file_identities_known())
			{
				skip_without_identities(L"Convert reviewed execution");
				return;
			}
			const auto root = system_fixtures::fixture_folder(L"iw30-convert-tests");
			std::error_code error;
			const bool owned = !root.empty() && std::filesystem::create_directory(root, error);
			reporter.check(owned && !error, L"Convert tests create an isolated owned folder");
			if (!owned || error) return;
			struct Cleanup
			{
				std::filesystem::path path;
				~Cleanup()
				{
					std::error_code ignored;
					std::filesystem::remove_all(path, ignored);
				}
			} cleanup{root};
			const auto write = [](const std::filesystem::path& path, const std::string& bytes)
			{
				std::ofstream file(path, std::ios::binary | std::ios::trunc);
				file << bytes;
			};
			const auto read = [](const std::filesystem::path& path)
			{
				std::ifstream file(path, std::ios::binary);
				return std::string(std::istreambuf_iterator<char>(file), {});
			};
			files::DecodedImage image;
			image.width = 4;
			image.height = 2;
			image.pixels.assign(8, 0xff336699u);
			const auto source = root / L"photo.png";
			const auto second = root / L"second.png";
			reporter.check(files::save_image(image, source, files::ImageSaveFormat::png, {}, false) &&
			                   files::save_image(image, second, files::ImageSaveFormat::png, {}, false),
			               L"Convert fixtures use a real decodable image");
			const auto original = read(source);
			convert::Settings settings;
			settings.format = files::ImageSaveFormat::png;
			reporter.check(!convert::analyze({source}, settings).can_run(), L"a missing destination blocks conversion");
			settings.destination = root / L"output";
			settings.limitEnabled = true;
			settings.maximumDimension = 0;
			reporter.check(!convert::settings_problem(settings).empty(),
			               L"an enabled zero dimension has a Run blocker");
			settings.maximumDimension = 2;
			auto reviewed = convert::analyze({source}, settings);
			const auto originalChange = reviewed.rows.front().change;
			const auto generation = reviewed.generation;
			const auto preview = convert::describe_changes(reviewed.rows.front(), settings);
			settings.maximumDimension = 1;
			settings.quality = 42;
			reporter.check(preview.find(L"2 x 1") != std::wstring::npos &&
			                   convert::describe_changes(reviewed.rows.front(), settings).find(L"1 x 1") !=
			                       std::wstring::npos &&
			                   reviewed.generation == generation && reviewed.rows.front().change == originalChange,
			               L"dimension and quality previews preserve the immutable filesystem plan and its generation");

			settings.destination = root;
			settings.policy = tasks::CollisionPolicy::replace;
			reporter.check(!convert::analyze({source}, settings).can_run(),
			               L"Replace cannot overwrite the original photo in its own folder");
			settings.policy = tasks::CollisionPolicy::skip;
			reporter.check(!convert::analyze({source}, settings).can_run(), L"an all-skipped conversion cannot run");
			settings.policy = tasks::CollisionPolicy::autoRename;
			auto autoPlan = convert::analyze({source}, settings);
			reporter.check(autoPlan.can_run() && !paths::equal(source, autoPlan.rows.front().destination),
			               L"Auto-rename retains originals while converting into their own folder");

			settings.destination = root / L"output";
			settings.policy = tasks::CollisionPolicy::block;
			auto appeared = convert::analyze({source}, settings);
			std::filesystem::create_directory(settings.destination, error);
			write(appeared.rows.front().destination, "arrived after Review");
			tasks::run_plan(appeared, {}, convert::run_options(settings, {source}));
			reporter.check(appeared.rows.front().state == tasks::RowState::skipped &&
			                   read(appeared.rows.front().destination) == "arrived after Review" &&
			                   read(source) == original,
			               (L"an unreviewed arrival is skipped without changing any bytes: " +
			                tasks::summarize_results(appeared))
			                   .c_str());

			settings.policy = tasks::CollisionPolicy::replace;
			auto replacement = convert::analyze({source}, settings);
			reporter.check(!replacement.can_run() && !replacement.rows.front().replace,
			               L"the retired Replace setting does not authorize overwriting existing output");
			settings.policy = tasks::CollisionPolicy::autoRename;
			auto named = convert::analyze({source}, settings);
			tasks::run_plan(named, {}, convert::run_options(settings, {source}));
			const auto converted = files::load_image(named.rows.front().destination);
			reporter
				.check(named.count(tasks::RowState::success) == 1 && converted.width == 1 && converted.height == 1 &&
			               read(source) == original &&
			               read(appeared.rows.front().destination) == "arrived after Review",
			           L"Auto-rename writes the requested transformation and retains the existing output and original");

			settings.destination = root / L"cancel";
			settings.policy = tasks::CollisionPolicy::block;
			auto cancelled = convert::analyze({source, second}, settings);
			std::stop_source stop;
			auto options = convert::run_options(settings, {source, second});
			options.progress = [&stop](const size_t complete, size_t)
			{
				if (complete == 1) stop.request_stop();
			};
			tasks::run_plan(cancelled, stop.get_token(), options);
			reporter.check(cancelled.count(tasks::RowState::success) == 1 &&
			                   cancelled.count(tasks::RowState::notRun) == 1 &&
			                   std::filesystem::exists(cancelled.rows.front().destination) &&
			                   !std::filesystem::exists(cancelled.rows.back().destination),
			               (L"cancellation keeps completed output: " + tasks::summarize_results(cancelled)).c_str());

			const auto malformed = root / L"malformed.png";
			write(malformed, "not an image");
			settings.destination = root / L"continue";
			auto continued = convert::analyze({malformed, second}, settings);
			tasks::run_plan(continued, {}, convert::run_options(settings, {malformed, second}));
			reporter.check(continued.rows[0].state == tasks::RowState::failed &&
			                   continued.rows[1].state == tasks::RowState::success,
			               L"a decoding failure does not prevent a later conversion");
			settings.destination = root / L"changed-source";
			auto stalePhoto = convert::analyze({source}, settings);
			write(source, "a replacement photo");
			tasks::run_plan(stalePhoto, {}, convert::run_options(settings, {source}));
			reporter.check(stalePhoto.count(tasks::RowState::failed) == 1 &&
			                   !std::filesystem::exists(stalePhoto.rows.front().destination),
			               L"conversion refuses a source changed since its dimensions were reviewed");
			const auto missingSource = root / L"missing-source.png";
			reporter.check(files::save_image(image, missingSource, files::ImageSaveFormat::png, {}, false),
			               L"the missing-source fixture is created");
			settings.destination = root / L"missing-source-output";
			auto missingSourcePlan = convert::analyze({missingSource}, settings);
			std::filesystem::remove(missingSource, error);
			tasks::run_plan(missingSourcePlan, {}, convert::run_options(settings, {missingSource}));
			reporter.check(missingSourcePlan.count(tasks::RowState::failed) == 1 &&
			                   missingSourcePlan.rows.front().detail.find(L"Analyze again") != std::wstring::npos,
			               L"a source removed after Review fails with an actionable explanation");
		}

		void test_tools_configuration(Reporter& reporter)
		{
			reporter.section(L"tools configuration");
			constexpr std::wstring_view document =
				LR"({"tools":{"folders":["C:\\Apps"],"apps":[)"
				LR"({"exe":"paint.exe","invoke":"{exe-path} {item-path}","extensions":"jpg,PNG","text":"Paint"},)"
				LR"({"invoke":"{exe-path}","text":"No executable"},)"
				LR"({"exe":"only.exe","text":"No template"}]}})";
			const auto configuration = tools::parse_configuration(document);
			reporter.check(configuration.valid, L"a well-formed document is accepted");
			reporter.check(configuration.folders.size() == 1, L"configured search roots are read");
			reporter.check(configuration.apps.size() == 1, L"a declaration without exe or invoke is rejected outright");
			reporter.check(configuration.issues.size() == 2,
			               L"each unusable declaration produces a user-visible configuration issue");
			reporter.check(!tools::declaration_is_usable({L"", L"{exe-path}"}) &&
			                   !tools::declaration_is_usable({L"a.exe", L""}) &&
			                   tools::declaration_is_usable({L"a.exe", L"{exe-path}"}),
			               L"both exe and invoke are required");

			const auto extensions = tools::split_extensions(L"jpg, PNG;.tif");
			reporter.check(extensions.size() == 3 && extensions[0] == L".jpg" && extensions[1] == L".png" &&
			                   extensions[2] == L".tif",
			               L"extensions are normalised to lowercase with a leading dot");
			reporter.check(tools::split_extensions(L"jpg,JPG").size() == 1,
			               L"an extension repeated in one declaration is listed once");

			bool hasGroup = false;
			reporter.check(tools::parse_group(L"photo", hasGroup) == files::ItemKind::image && hasGroup,
			               L"the photo media group is recognised");
			tools::parse_group(L"nonsense", hasGroup);
			reporter.check(!hasGroup, L"an unknown media group leaves the tool without one");

			std::wstring nested(64, L'[');
			reporter.check(!tools::parse_configuration(L"{\"tools\":{\"apps\":" + nested).valid,
			               L"a document nested past the limit is rejected without throwing");
			reporter.check(!tools::parse_configuration(L"not json at all").valid,
			               L"a document that is not JSON is rejected");
			reporter.check(!tools::parse_configuration(L"").valid, L"an empty document is rejected");

			std::vector<tools::InstalledTool> installed;
			installed.push_back(
				{L"Group tool", L"C:\\Apps\\group.exe", L"{exe-path} {item-path}", {}, files::ItemKind::image, true});
			installed.push_back(
				{L"Both", L"C:\\Apps\\both.exe", L"{exe-path} {item-path}", {L".jpg"}, files::ItemKind::image, true});
			installed.push_back({L"Extension tool", L"C:\\Apps\\ext.exe", L"{exe-path} {item-path}", {L".JPG"}});
			const auto matched = tools::tools_for(installed, L"C:\\photos\\a.jpg");
			reporter.check(matched.size() == 3, L"extension and media-group tools are both offered");
			reporter.check(matched[0]->name == L"Both" && matched[1]->name == L"Extension tool" &&
			                   matched[2]->name == L"Group tool",
			               L"extension tools sort before group tools");
			reporter.check(std::ranges::count(matched, installed.data() + 1) == 1,
			               L"a tool matching by extension and by group is listed once");
			reporter.check(tools::tools_for(installed, L"C:\\photos\\a.txt").empty(),
			               L"an unsupported extension offers no tool");

			using system_fixtures::fixture_path;
			using Arguments = std::vector<std::wstring>;
			const auto spelled = [](const std::wstring_view windows)
			{
				return fixture_path(windows).wstring();
			};
			const tools::InstalledTool spaced{L"Spaced", fixture_path(L"C:\\Program Files\\App\\run.exe"),
			                                  L"{exe-path} --open {item-path}"};
			reporter.check(tools::build_arguments(spaced, fixture_path(L"C:\\my photos\\a b.jpg")) ==
			                   Arguments{L"--open", spelled(L"C:\\my photos\\a b.jpg")},
			               L"the template's own program token is dropped and a path with spaces is one argument");
			const tools::InstalledTool plain{L"Plain", fixture_path(L"C:\\Apps\\run.exe"), L"{exe-path} {item-path}"};
			reporter.check(tools::build_arguments(plain, fixture_path(L"C:\\a.jpg")) ==
			                   Arguments{spelled(L"C:\\a.jpg")},
			               L"an item path is an argument of its own");
			const tools::InstalledTool alreadyQuoted{L"Quoted", fixture_path(L"C:\\Apps\\run.exe"),
			                                         L"  \"{exe-path}\" --open \"{item-path}\""};
			reporter.check(tools::build_arguments(alreadyQuoted, fixture_path(L"C:\\my photos\\a.jpg")) ==
			                   Arguments{L"--open", spelled(L"C:\\my photos\\a.jpg")},
			               L"templates which quote placeholders give the path as it is, without the quotes");
			const auto awkward = fixture_path(L"C:\\photos\\\"a\" $b `c` d\\");
			reporter.check(tools::build_arguments(plain, awkward) == Arguments{awkward.wstring()},
			               L"quotes, dollar signs, backquotes and a trailing backslash reach the tool unescaped");
			const std::array<std::filesystem::path, 2> multiple{fixture_path(L"C:\\my photos\\first.jpg"),
			                                                    fixture_path(L"C:\\my photos\\second \u00e9.jpg")};
			const tools::InstalledTool multi{L"Multi", fixture_path(L"C:\\Apps\\run.exe"),
			                                 L"{exe-path} --open {item-paths}"};
			reporter.check(tools::accepts_multiple_items(multi) &&
			                   tools::build_arguments(multi, multiple) ==
			                       Arguments{L"--open", spelled(L"C:\\my photos\\first.jpg"),
			                                 spelled(L"C:\\my photos\\second \u00e9.jpg")},
			               L"an opted-in tool receives every selected path, each an argument of its own");
			const tools::InstalledTool multiQuoted{L"Multi", fixture_path(L"C:\\Apps\\run.exe"),
			                                       L"{exe-path} --open \"{item-paths}\""};
			reporter.check(tools::build_arguments(multiQuoted, multiple) == tools::build_arguments(multi, multiple),
			               L"quoting the multi-item placeholder does not combine all paths into one argument");
			reporter.check(!tools::accepts_multiple_items(plain) && tools::build_arguments(plain, multiple).empty(),
			               L"a single-file declaration cannot silently receive a multi-file invocation");
			const std::vector<tools::InstalledTool>
				mixedTools{{L"Photo batch",
			                L"C:\\Apps\\photo.exe",
			                L"{exe-path} {item-paths}",
			                {L".jpg"},
			                files::ItemKind::image,
			                true},
			               {L"JPEG batch", L"C:\\Apps\\jpeg.exe", L"{exe-path} {item-paths}", {L".jpg"}},
			               {L"Legacy", L"C:\\Apps\\legacy.exe", L"{exe-path} {item-path}", {L".jpg"}}};
			const std::array<std::filesystem::path, 2> mixedFiles{L"C:\\a.jpg", L"C:\\b.png"};
			const auto mixedMatches = tools::tools_for(mixedTools, mixedFiles);
			reporter.check(
				mixedMatches.size() == 2 && mixedMatches[0]->name == L"Photo batch" &&
					mixedMatches[1]->name == L"Legacy",
				L"mixed file types require a batch tool to accept every item while legacy tools retain first-item behavior");
			const std::vector<tools::InstalledTool>
				aliases{{L"JPEG alias", L"C:\\Apps\\photo.exe", L"{exe-path} {item-paths}", {L".jpg"}},
			            {L"PNG alias", L"C:\\Apps\\photo.exe", L"{exe-path} {item-paths}", {L".png"}}};
			reporter.check(
				tools::tools_for(aliases, mixedFiles).size() == 1,
				L"declarations of the same executable and template combine their accepted file types without duplicate entries");
			reporter.check(!tools::declaration_is_usable({L"C:\\Apps\\run.exe", L"{exe-path} {item-path}"}) &&
			                   !tools::declaration_is_usable({L"run.exe", L"other.exe {item-path}"}) &&
			                   !tools::declaration_is_usable({L"run.exe", L"{exe-path}suffix {item-path}"}) &&
			                   tools::declaration_is_usable({L"run", L"{exe-path} {item-path}"}),
			               L"tools require discovered executable base names rather than paths or arbitrary commands");
			system_fixtures::check_program_names(reporter);
			const std::wstring_view invalidDocuments[]{LR"({"tools":{"folders":["C:\\Apps"},"apps":[]}})",
			                                           LR"({"tools":{}} trailing)",
			                                           LR"({"tools":{"folders":false}})",
			                                           LR"({"tools":{},"unknown":banana})",
			                                           LR"({"tools":{},"unknown":01})",
			                                           LR"({"tools":{},"unknown":1.})",
			                                           LR"({"tools":{},"unknown":1e+})",
			                                           LR"({"tools":{},"unknown":"\q"})",
			                                           LR"({"tools":{},"unknown":"\u12"})",
			                                           LR"({"tools":{},"unknown":"\ud800"})",
			                                           LR"({"tools":{},"unknown":"\udc00"})",
			                                           L"{\"tools\":{},\"unknown\":\"raw\nnewline\"}",
			                                           LR"({"tools":{},"unknown":[1,]})"};
			for (const auto invalid : invalidDocuments)
				reporter.check(!tools::parse_configuration(invalid).valid, L"malformed JSON is rejected completely");
			reporter.check(tools::parse_configuration(
							   LR"({"tools":{},"maps":{"ignored":[-0.5e+2,true,false,null,"\ud83d\ude00"]}})")
			                   .valid,
			               L"empty tools and well-formed ignored JSON values, including Unicode pairs, are accepted");
			const auto wrongFieldType = tools::parse_configuration(
				LR"({"tools":{"apps":[{"exe":12,"invoke":"{exe-path}"},{"exe":"ok.exe","invoke":"{exe-path}"}]}})");
			reporter.check(wrongFieldType.valid && wrongFieldType.apps.size() == 1,
			               L"a malformed app declaration is omitted without hiding the other valid declarations");
			const auto deep = L"{\"tools\":{},\"unknown\":" + std::wstring(32, L'[') + L"null" +
			                  std::wstring(32, L']') + L"}";
			reporter.check(!tools::parse_configuration(deep).valid, L"ignored values obey the JSON depth bound");
			reporter.check(!tools::parse_configuration(std::wstring(256 * 1024 + 1, L' ')).valid,
			               L"the in-memory JSON reader enforces its document size bound");
			installed.push_back(installed[1]);
			reporter.check(tools::tools_for(installed, L"C:\\photos\\a.jpg").size() == 3,
			               L"duplicate declarations of the same executable and command are listed once");

			const auto root = system_fixtures::fixture_folder(L"tools-test-fixture");
			std::error_code error;
			const bool created = !root.empty() && std::filesystem::create_directory(root, error);
			reporter.check(created && !error, L"an isolated discovery fixture can be created");
			if (created && !error)
			{
				struct Cleanup
				{
					std::filesystem::path path;
					~Cleanup()
					{
						std::error_code ignored;
						std::filesystem::remove_all(path, ignored);
					}
				} cleanup{root};
				reporter.section(L"diagnostics reach the run's log");
				{
					static std::vector<std::string> observed;
					observed.clear();
					::core::set_log_observer([](const std::string_view line) { observed.emplace_back(line); });
					diagnostics::write(L"first line\nUnicode \u00e9 \u4e2d\r\n");
					::core::set_log_observer(nullptr);
					reporter.check(observed.size() == 2 && observed[0].contains("first line") &&
					                   observed[1].contains("Unicode \xc3\xa9 \xe4\xb8\xad") &&
					                   !observed[1].contains('\r'),
					               L"each line of a diagnostic is a UTF-8 line of the run's log");
				}
				reporter.section(L"tools discovery and configuration diagnostics");
				const auto fourth = root / L"one" / L"two" / L"three" / L"four";
				std::filesystem::create_directories(fourth / L"five", error);
				std::ofstream(fourth / system_fixtures::program_fixture(L"PaInT.EXE")) << "fixture";
				std::ofstream(fourth / L"five" / system_fixtures::program_fixture(L"hidden.exe")) << "fixture";
				tools::Configuration discovery;
				discovery.valid = true;
				discovery.folders.push_back(root);
				discovery.apps = {{L"paint", L"{exe-path} {item-path}", L"jpg"},
				                  {system_fixtures::program_fixture(L"hidden.exe"), L"{exe-path} {item-path}", L"jpg"},
				                  {L"missing.exe", L"{exe-path} {item-path}", L"jpg"},
				                  {L"paint.exe", L"undiscovered.exe {item-path}", L"jpg"}};
				const auto found = tools::discover(discovery);
				reporter.check(found.size() == 1 &&
				                   paths::iequals(found.front().executable.filename().wstring(),
				                                  desktop::wide(::platform::executable_file_name("paint"))),
				               L"discovery includes depth four, ignores depth five, and matches executable base names "
				               L"without regard to case");
				reporter.check(tools::discover(discovery, 0).empty(),
				               L"zero search depth examines only the configured root");
				std::stop_source closing;
				closing.request_stop();
				std::vector<std::wstring> closingIssues;
				reporter.check(tools::discover(discovery, 4, &closingIssues, closing.get_token()).empty() &&
				                   closingIssues.empty(),
				               L"a stopped discovery finds nothing and reports no tool missing");
				auto lacking = discovery;
				lacking.folders.push_back(root / L"not-here");
				std::vector<std::wstring> lackingIssues;
				reporter.check(tools::discover(lacking, 4, &lackingIssues).size() == 1 && lackingIssues.empty(),
				               L"a tool or search folder this computer lacks is not a configuration problem");
				auto relative = discovery;
				relative.folders.push_back(L"relative");
				std::vector<std::wstring> relativeIssues;
				tools::discover(relative, 4, &relativeIssues);
				reporter.check(relativeIssues.size() == 1, L"a relative search folder is a configuration problem");

				std::ofstream(root / L"paint.exe") << "fixture";
				std::string escapedRoot;
				for (const auto character : root.u8string())
				{
					if (character == u8'\\') escapedRoot += '\\';
					escapedRoot += static_cast<char>(character);
				}
				const auto configurationPath = root / L"tools.json";
				{
					std::ofstream stream(configurationPath, std::ios::binary);
					stream << "\xef\xbb\xbf{\"tools\":{\"folders\":[\"" << escapedRoot
						   << "\"],\"apps\":[{\"exe\":\"paint.exe\",\"invoke\":\"{exe-path} {item-path}\","
							  "\"extensions\":\"jpg\",\"text\":\"\xc3\x89"
							  "diteur\"}]}}";
				}
				tools::ToolTable table;
				table.load(configurationPath);
				reporter.check(table.installed().size() == 1 && table.installed().front().name == L"\u00c9diteur",
				               L"UTF-8 tool names and a UTF-8 BOM are decoded losslessly");
				table.load(configurationPath, closing.get_token());
				reporter.check(table.installed().empty(), L"a tool table loaded as the app closes stays empty");
				{
					std::ofstream stream(configurationPath, std::ios::binary);
					stream << "{\"tools\":{\"folders\":[\"" << escapedRoot
						   << "\"],\"apps\":[{\"exe\":\"paint.exe\",\"invoke\":\"{exe-path} {item-path}\","
							  "\"text\":\"Paint\"},{\"exe\":\"absent.exe\",\"invoke\":\"{exe-path} {item-path}\","
							  "\"text\":\"Absent\"}]}}";
				}
				table.load(configurationPath);
				const auto summary = table.issue_summary();
				reporter.check(table.issues().empty() && table.installed().size() == 1 &&
				                   summary.find(L"Found:\nPaint: ") != std::wstring::npos &&
				                   summary.find(L"Not found on this computer:\nAbsent") != std::wstring::npos,
				               L"a tool this computer lacks is listed as not found, not as a problem");
				{
					std::ofstream stream(configurationPath, std::ios::binary);
					stream << "{\"tools\":{},\"text\":\"\xc0\xaf\"}";
				}
				table.load(configurationPath);
				reporter.check(table.installed().empty(),
				               L"invalid UTF-8 clears the table instead of guessing Latin-1");
				reporter.check(!table.issues().empty(), L"invalid tool files retain a visible diagnostic");
				table.load(root / L"missing-tools.json");
				reporter.check(table.installed().empty() && !table.issues().empty() &&
				                   table.issue_summary().find(L"missing-tools.json") != std::wstring::npos,
				               L"a missing tool file identifies the configuration path rather than failing silently");
				const auto reviewedPath = root / L"reviewed.jpg";
				const auto replacementPath = root / L"replacement.jpg";
				std::ofstream(reviewedPath) << "same data";
				std::ofstream(replacementPath) << "same data";
				const auto modified = std::filesystem::last_write_time(reviewedPath, error);
				if (!error) std::filesystem::last_write_time(replacementPath, modified, error);
				if (!file_identities_known())
				{
					skip_without_identities(L"Transfer destination snapshots");
					return;
				}
				const auto reviewed = files::snapshot_file(reviewedPath);
				reporter.check(!error && reviewed && files::matches_snapshot(reviewedPath, *reviewed),
				               L"a transfer destination snapshot recognizes the unchanged reviewed file");
				reporter
					.check(reviewed && !files::matches_snapshot(replacementPath, *reviewed),
				           L"file identity distinguishes different destinations with identical data and timestamps");
				std::filesystem::remove(reviewedPath, error);
				if (!error) std::filesystem::rename(replacementPath, reviewedPath, error);
				reporter.check(!error && reviewed && !files::matches_snapshot(reviewedPath, *reviewed),
				               L"an externally replaced transfer destination no longer matches Review");
				const auto absentPath = root / L"not-reviewed.jpg";
				const auto absent = files::snapshot_file(absentPath);
				std::ofstream(absentPath) << "created after review";
				reporter.check(absent && !absent->exists && !files::matches_snapshot(absentPath, *absent),
				               L"a destination created after Review is not granted overwrite permission");
				const auto transferSource = root / L"transfer-source.jpg";
				std::ofstream(transferSource) << "source bytes";
				bool writeBlocked = false;
				const auto refusedCopy = files::copy_file_to(transferSource, reviewedPath, true, [&]
				{
					std::ofstream writer(reviewedPath);
					writeBlocked = !writer;
					if (writer) writer << "unexpected write";
					return false;
				});
				std::string preservedDestination;
				{
					std::ifstream stream(reviewedPath);
					std::getline(stream, preservedDestination);
				}
				if (system_fixtures::held_files_are_exclusive())
					reporter.check(refusedCopy == std::errc::operation_canceled && writeBlocked &&
					                   preservedDestination == "same data",
					               L"the pinned destination denies a concurrent writer and survives a refused commit");
				else
					reporter.check(refusedCopy == std::errc::operation_canceled && !writeBlocked,
					               L"a refused commit leaves the destination to the writer the system let in");
				const auto moveTarget = root / L"move-target.jpg";
				const auto refusedMove = files::move_file_to(transferSource, moveTarget, false, [] { return false; });
				reporter.check(refusedMove == std::errc::operation_canceled &&
				                   std::filesystem::exists(transferSource) && !std::filesystem::exists(moveTarget),
				               L"a refused move commit neither removes the source nor creates an unreviewed target");
			}
		}

		void test_rename_staging(Reporter& reporter)
		{
			reporter.section(L"rename staging");
			reporter.check(rename::sidecar_destination(L"C:\\a\\photo.xmp", L"C:\\a\\photo.jpg", L"C:\\a\\new.jpg") ==
			                   L"C:\\a\\new.xmp",
			               L"a stem sidecar follows the primary's new stem");
			reporter.check(rename::sidecar_destination(L"C:\\a\\photo.jpg.thm", L"C:\\a\\photo.jpg",
			                                           L"C:\\a\\new.jpg") == L"C:\\a\\new.jpg.thm",
			               L"a full-name sidecar keeps the primary's whole new name");

			if (!file_identities_known())
			{
				skip_without_identities(L"Rename staging");
				return;
			}
			std::error_code error;
			const auto root = system_fixtures::fixture_folder(L"iw30-rename-tests");
			const bool owned = !root.empty() && std::filesystem::create_directory(root, error);
			reporter.check(owned && !error, L"Rename tests create an isolated owned folder");
			if (!owned || error) return;
			struct Cleanup
			{
				std::filesystem::path path;
				~Cleanup()
				{
					std::error_code ignored;
					std::filesystem::remove_all(path, ignored);
				}
			} cleanup{root};
			const auto write = [&root](const std::wstring& name, const std::string& content)
			{
				std::ofstream stream(root / name, std::ios::binary);
				stream.write(content.data(), static_cast<std::streamsize>(content.size()));
			};
			const auto content = [&root](const std::wstring& name)
			{
				std::ifstream stream(root / name, std::ios::binary);
				std::string text;
				std::getline(stream, text);
				return text;
			};
			const auto row = [](const std::filesystem::path& source, const std::filesystem::path& destination)
			{
				tasks::TaskRow value;
				value.source = source;
				value.destination = destination;
				value.state = tasks::RowState::ready;
				return value;
			};

			// A two-file name swap: neither file may be destroyed by the other taking its name.
			write(L"a.txt", "first");
			write(L"b.txt", "second");
			{
				tasks::TaskPlan plan;
				plan.rows.push_back(row(root / L"a.txt", root / L"b.txt"));
				plan.rows.push_back(row(root / L"b.txt", root / L"a.txt"));
				rename::Staging staging;
				const auto planned = [&plan](const std::filesystem::path& path)
				{
					return std::ranges::any_of(plan.rows, [&path](const tasks::TaskRow& value)
					{ return paths::equal(value.source, path); });
				};
				const std::stop_source running;
				tasks::run_plan(plan, running.get_token(),
				                {{},
				                 [&staging, &planned](tasks::TaskRow& value)
				{ rename::rename_row(value, staging, planned); },
				                 {}});
				reporter.check(plan.count(tasks::RowState::success) == 2, L"a two-file name swap completes");
				reporter.check(staging.pending() == 0, L"nothing is left under a temporary name");
			}
			reporter.check(content(L"a.txt") == "second" && content(L"b.txt") == "first",
			               L"a swap exchanges the two files rather than destroying one");

			// A three-file cycle: a -> b -> c -> a.
			write(L"c1.txt", "one");
			write(L"c2.txt", "two");
			write(L"c3.txt", "three");
			{
				tasks::TaskPlan plan;
				plan.rows.push_back(row(root / L"c1.txt", root / L"c2.txt"));
				plan.rows.push_back(row(root / L"c2.txt", root / L"c3.txt"));
				plan.rows.push_back(row(root / L"c3.txt", root / L"c1.txt"));
				rename::Staging staging;
				const auto planned = [&plan](const std::filesystem::path& path)
				{
					return std::ranges::any_of(plan.rows, [&path](const tasks::TaskRow& value)
					{ return paths::equal(value.source, path); });
				};
				const std::stop_source running;
				tasks::run_plan(plan, running.get_token(),
				                {{},
				                 [&staging, &planned](tasks::TaskRow& value)
				{ rename::rename_row(value, staging, planned); },
				                 {}});
				reporter.check(plan.count(tasks::RowState::success) == 3, L"a three-file cycle completes");
			}
			reporter.check(content(L"c2.txt") == "one" && content(L"c3.txt") == "two" && content(L"c1.txt") == "three",
			               L"every file in a cycle ends up with the right contents");

			// Sidecars move as one logical rename with their primary.
			write(L"photo.jpg", "pixels");
			write(L"photo.xmp", "metadata");
			write(L"photo.jpg.thm", "thumb");
			{
				auto value = row(root / L"photo.jpg", root / L"holiday.jpg");
				value.sidecars = files::sidecar_paths(root / L"photo.jpg");
				rename::Staging staging;
				rename::rename_row(value, staging, {});
				reporter.check(value.sidecars.size() == 2, L"both companion conventions are collected");
			}
			reporter.check(std::filesystem::exists(root / L"holiday.jpg", error) &&
			                   std::filesystem::exists(root / L"holiday.xmp", error) &&
			                   std::filesystem::exists(root / L"holiday.jpg.thm", error) &&
			                   !std::filesystem::exists(root / L"photo.jpg", error),
			               L"sidecars are renamed with their primary");

			// A destination that appeared since Review and is not one of ours is skipped.
			write(L"src.txt", "source");
			write(L"taken.txt", "existing");
			{
				auto value = row(root / L"src.txt", root / L"taken.txt");
				rename::Staging staging;
				rename::rename_row(value, staging, {});
				reporter.check(value.state == tasks::RowState::skipped,
				               L"an occupied destination outside the plan is skipped, not overwritten");
			}
			reporter.check(content(L"taken.txt") == "existing" && std::filesystem::exists(root / L"src.txt", error),
			               L"a skipped row leaves both files exactly where they were");

			// Anything still staged is restored when the run's staging is destroyed.
			write(L"parked.txt", "parked");
			{
				rename::Staging staging;
				reporter.check(staging.stage(root / L"parked.txt") && staging.pending() == 1,
				               L"staging moves a file to a temporary name");
				reporter.check(!std::filesystem::exists(root / L"parked.txt", error),
				               L"the original name is free while the file is staged");
			}
			reporter.check(std::filesystem::exists(root / L"parked.txt", error) && content(L"parked.txt") == "parked",
			               L"a file left staged is restored by the destructor, not only on success");

			reporter.section(L"Batch Rename copies and sidecars");
			write(L"r2.jpg", "two");
			write(L"r1.jpg", "one");
			write(L"r2.xmp", "two metadata");
			write(L"r1.xmp", "one metadata");
			auto swap = rename::analyze({root / L"r2.jpg", root / L"r1.jpg"}, L"r#", 1, tasks::CollisionPolicy::block);
			reporter.check(!swap.can_run() && swap.rows.size() == 2 && swap.collisions == 2 &&
			                   content(L"r1.jpg") == "one" && content(L"r2.xmp") == "two metadata",
			               L"an apparent name exchange is treated as two collisions without touching the originals");

			write(L"keep.txt", "keep");
			auto noOp = rename::analyze({root / L"keep.txt"}, L"{name}", 1, tasks::CollisionPolicy::block);
			reporter.check(!noOp.can_run() && noOp.rows.front().state == tasks::RowState::skipped &&
			                   noOp.rows.front().source.native() == noOp.rows.front().destination.native(),
			               L"an all-no-op review has no writing row or direction arrow");
			write(L"case.txt", "case");
			auto caseOnly = rename::direct_plan(root / L"case.txt", L"CASE.txt");
			tasks::run_plan(caseOnly, {}, rename::run_options(caseOnly));
			reporter.check(caseOnly.count(tasks::RowState::success) == 1 &&
			                   std::ranges::any_of(std::filesystem::directory_iterator(root), [](const auto& entry)
			{ return entry.path().filename() == L"CASE.txt"; }),
			               (L"case-only rename commits: " + tasks::summarize_results(caseOnly)).c_str());
			std::filesystem::create_directory(root / L"folder.with.dots", error);
			auto folderNoOp = rename::analyze({root / L"folder.with.dots"}, L"{name}", 1,
			                                  tasks::CollisionPolicy::block);
			reporter.check(!folderNoOp.can_run() && folderNoOp.rows.front().state == tasks::RowState::blocked,
			               L"Batch Rename does not operate on folder trees");
			auto folderRename = rename::direct_plan(root / L"folder.with.dots", L"new-folder");
			tasks::run_plan(folderRename, {}, rename::run_options(folderRename));
			reporter.check(folderRename.count(tasks::RowState::success) == 1 &&
			                   std::filesystem::exists(root / L"new-folder"),
			               L"renaming a dotted folder does not append a spurious extension");

			reporter
				.check(!rename::analyze({root / L"keep.txt"}, L"bad:name", 1, tasks::CollisionPolicy::block).can_run(),
			           L"invalid generated names block the reviewed plan");
			write(L"other.txt", "other");
			auto duplicates = rename::analyze({root / L"keep.txt", root / L"other.txt"}, L"same", 1,
			                                  tasks::CollisionPolicy::block);
			reporter.check(!duplicates.can_run(), L"two primary destinations cannot claim one name");
			auto unique = rename::analyze({root / L"keep.txt", root / L"other.txt"}, L"same", 1,
			                              tasks::CollisionPolicy::autoRename);
			reporter.check(unique.can_run() && !paths::equal(unique.rows[0].destination, unique.rows[1].destination),
			               L"Auto-rename resolves duplicate destinations inside the plan");
			auto retained = rename::analyze({root / L"keep.txt", root / L"other.txt"}, L"keep", 1,
			                                tasks::CollisionPolicy::replace);
			reporter.check(!retained.can_run(), L"Replace cannot consume a selected original held by a no-op row");
			write(L"chain1.txt", "one");
			write(L"chain2.txt", "two");
			write(L"chain3.txt", "three");
			auto skippedChain = rename::analyze({root / L"chain1.txt", root / L"chain2.txt"}, L"chain#", 2,
			                                    tasks::CollisionPolicy::skip);
			reporter.check(!skippedChain.can_run() && skippedChain.count(tasks::RowState::skipped) == 2,
			               L"a skipped dependency is not advertised as a source that a preceding row can vacate");
			write(L"shared.jpg", "jpeg");
			write(L"shared.png", "png");
			write(L"shared.xmp", "shared metadata");
			write(L"shared.jpg.xmp", "JPEG metadata");
			reporter.check(files::sidecar_paths(root / L"shared.jpg") ==
			                       std::vector<std::filesystem::path>{root / L"shared.jpg.xmp"} &&
			                   files::sidecar_paths(root / L"shared.png").empty(),
			               L"an ambiguous stem sidecar is left alone while a file-qualified companion is used");

			write(L"companion.jpg", "primary");
			write(L"companion.xmp", "source metadata");
			write(L"next.xmp", "destination metadata");
			reporter
				.check(!rename::analyze({root / L"companion.jpg"}, L"next", 1, tasks::CollisionPolicy::block).can_run(),
			           L"a sidecar-only collision blocks Rename before any primary is moved");
			auto sidecarAuto = rename::analyze({root / L"companion.jpg"}, L"next", 1,
			                                   tasks::CollisionPolicy::autoRename);
			reporter.check(sidecarAuto.can_run() && sidecarAuto.rows.front().destination.filename() != L"next.jpg",
			               L"Auto-rename chooses a name free for the entire companion bundle");
			auto sidecarReplace = rename::analyze({root / L"companion.jpg"}, L"next", 1,
			                                      tasks::CollisionPolicy::replace);
			reporter.check(!sidecarReplace.can_run() && !sidecarReplace.rows.front().replace,
			               L"the retired Replace policy cannot overwrite a companion");
			auto forgedRename = sidecarAuto;
			forgedRename.rows.front().replace = true;
			tasks::run_plan(forgedRename, {}, rename::run_options(sidecarAuto));
			reporter.check(forgedRename.count(tasks::RowState::failed) == 1 &&
			                   content(L"next.xmp") == "destination metadata",
			               L"the copy runner refuses a forged replacement flag");
			tasks::run_plan(sidecarAuto, {}, rename::run_options(sidecarAuto));
			reporter.check(sidecarAuto.count(tasks::RowState::success) == 1 && content(L"next (2).jpg") == "primary" &&
			                   content(L"next (2).xmp") == "source metadata" &&
			                   content(L"next.xmp") == "destination metadata" &&
			                   content(L"companion.jpg") == "primary" && content(L"companion.xmp") == "source metadata",
			               L"a renamed bundle is copied without touching the original or the occupied companion");

			write(L"stale1.jpg", "first");
			write(L"stale2.jpg", "second");
			auto stale = rename::analyze({root / L"stale1.jpg", root / L"stale2.jpg"}, L"fresh-#", 1,
			                             tasks::CollisionPolicy::block);
			write(L"stale2.xmp", "a new companion");
			tasks::run_plan(stale, {}, rename::run_options(stale));
			reporter.check(stale.rows[0].state == tasks::RowState::success &&
			                   stale.rows[1].state == tasks::RowState::failed && content(L"stale1.jpg") == "first" &&
			                   content(L"fresh-1.jpg") == "first",
			               (L"a changed companion refuses its row only: " + tasks::summarize_results(stale)).c_str());
			auto changedSource = rename::analyze({root / L"stale1.jpg", root / L"stale2.jpg"}, L"changed-#", 1,
			                                     tasks::CollisionPolicy::block);
			write(L"stale2.jpg", "different source contents");
			tasks::run_plan(changedSource, {}, rename::run_options(changedSource));
			reporter.check(changedSource.rows[0].state == tasks::RowState::success &&
			                   changedSource.rows[1].state == tasks::RowState::failed &&
			                   content(L"stale1.jpg") == "first",
			               L"an earlier independent row is copied but a changed later source is refused");
			write(L"identity.txt", "same");
			auto identity = rename::analyze({root / L"identity.txt"}, L"identity-new", 1,
			                                tasks::CollisionPolicy::block);
			const auto timestamp = std::filesystem::last_write_time(root / L"identity.txt");
			std::filesystem::rename(root / L"identity.txt", root / L"identity-old.txt");
			write(L"identity.txt", "same");
			std::filesystem::last_write_time(root / L"identity.txt", timestamp);
			tasks::run_plan(identity, {}, rename::run_options(identity));
			reporter.check(identity.count(tasks::RowState::success) == 0 && content(L"identity.txt") == "same",
			               L"a substituted file is stale even when its size and modification time are unchanged");

			write(L"arrival1.txt", "first");
			write(L"arrival2.txt", "second");
			auto primaryArrival = rename::analyze({root / L"arrival1.txt", root / L"arrival2.txt"}, L"arrival-new-#", 1,
			                                      tasks::CollisionPolicy::block);
			write(L"arrival-new-1.txt", "arrived");
			tasks::run_plan(primaryArrival, {}, rename::run_options(primaryArrival));
			reporter.check(
				primaryArrival.rows[0].state == tasks::RowState::skipped &&
					primaryArrival.rows[1].state == tasks::RowState::success &&
					content(L"arrival-new-1.txt") == "arrived" && content(L"arrival-new-2.txt") == "second",
				L"a primary destination appearing after Review skips only that row and independent renames continue");

			write(L"sidecar-arrival1.jpg", "first");
			write(L"sidecar-arrival1.xmp", "first metadata");
			write(L"sidecar-arrival2.jpg", "second");
			auto sidecarArrival = rename::analyze({root / L"sidecar-arrival1.jpg", root / L"sidecar-arrival2.jpg"},
			                                      L"sidecar-new-#", 1, tasks::CollisionPolicy::block);
			write(L"sidecar-new-1.xmp", "arrived metadata");
			tasks::run_plan(sidecarArrival, {}, rename::run_options(sidecarArrival));
			reporter.check(
				sidecarArrival.rows[0].state == tasks::RowState::failed &&
					sidecarArrival.rows[1].state == tasks::RowState::success &&
					content(L"sidecar-arrival1.jpg") == "first" &&
					content(L"sidecar-new-1.xmp") == "arrived metadata" && content(L"sidecar-new-2.jpg") == "second",
				L"a sidecar destination appearing after Review fails only that row and independent renames continue");

			write(L"live1.jpg", "one");
			write(L"live2.jpg", "two");
			write(L"live3.jpg", "three");
			auto live = rename::analyze({root / L"live1.jpg", root / L"live2.jpg", root / L"live3.jpg"}, L"live-new-#",
			                            1, tasks::CollisionPolicy::block);
			auto liveOptions = rename::run_options(live);
			liveOptions.progress = [&](const size_t complete, size_t)
			{
				if (complete == 1) write(L"live2.xmp", "unreviewed metadata");
			};
			tasks::run_plan(live, {}, liveOptions);
			reporter.check(live.rows[0].state == tasks::RowState::success &&
			                   live.rows[1].state == tasks::RowState::failed &&
			                   live.rows[2].state == tasks::RowState::success && content(L"live2.jpg") == "two" &&
			                   content(L"live2.xmp") == "unreviewed metadata",
			               L"a new companion between rows refuses only its row and independent later rows still run");

			write(L"failure.jpg", "pixels");
			write(L"failure.xmp", "metadata");
			auto failedSidecar = row(root / L"failure.jpg", root / L"failed-out.jpg");
			failedSidecar.sidecars = {root / L"failure.xmp", root / L"failure.jpg.thm"};
			{
				rename::Staging staging;
				bool failed = false;
				try
				{
					rename::rename_row(failedSidecar, staging, {});
				}
				catch (...)
				{
					failed = true;
				}
				reporter.check(failed && content(L"failure.jpg") == "pixels" && content(L"failure.xmp") == "metadata" &&
				                   !std::filesystem::exists(root / L"failed-out.jpg") &&
				                   !std::filesystem::exists(root / L"failed-out.xmp"),
				               L"a late companion failure restores already-moved companions and primary");
			}

			write(L"cancel2.txt", "two");
			write(L"cancel1.txt", "one");
			auto partial = rename::analyze({root / L"cancel2.txt", root / L"cancel1.txt"}, L"cancel#", 1,
			                               tasks::CollisionPolicy::autoRename);
			std::stop_source cancelled;
			auto partialOptions = rename::run_options(partial);
			partialOptions.progress = [&cancelled](const size_t complete, size_t)
			{
				if (complete == 1) cancelled.request_stop();
			};
			tasks::run_plan(partial, cancelled.get_token(), partialOptions);
			reporter.check(partial.count(tasks::RowState::success) == 1 &&
			                   partial.count(tasks::RowState::notRun) == 1 && content(L"cancel1.txt") == "one" &&
			                   content(L"cancel1 (2).txt") == "two" && content(L"cancel2.txt") == "two",
			               L"cancellation leaves the completed copy, without moving either original");

			write(L"bundle2.jpg", "two");
			write(L"bundle1.jpg", "one");
			write(L"bundle1.xmp", "one metadata");
			write(L"bundle1 (2).jpg", "unrelated");
			auto bundleCancel = rename::analyze({root / L"bundle2.jpg", root / L"bundle1.jpg"}, L"bundle#", 1,
			                                    tasks::CollisionPolicy::autoRename);
			std::stop_source bundleStop;
			auto bundleOptions = rename::run_options(bundleCancel);
			bundleOptions.progress = [&bundleStop](const size_t complete, size_t)
			{
				if (complete == 1) bundleStop.request_stop();
			};
			tasks::run_plan(bundleCancel, bundleStop.get_token(), bundleOptions);
			reporter
				.check(bundleCancel.count(tasks::RowState::success) == 1 && content(L"bundle1.jpg") == "one" &&
			               content(L"bundle1 (2).jpg") == "unrelated" && content(L"bundle1 (3).jpg") == "two" &&
			               content(L"bundle1.xmp") == "one metadata" &&
			               !std::filesystem::exists(root / L"bundle2 (2).xmp"),
			           L"cancellation keeps the original bundle untouched and leaves the completed independent copy");

			write(L"guard.txt", "guarded original");
			{
				rename::Staging staging;
				reporter.check(staging.stage(root / L"guard.txt"), L"the recovery fixture is staged");
				write(L"guard.txt", "new arrival");
				const auto recovered = staging.restore();
				reporter.check(recovered.size() == 1 && !recovered.front().failed && staging.pending() == 0 &&
				                   content(L"guard.txt") == "new arrival" &&
				                   content(L"guard (2).txt") == "guarded original",
				               L"bounded restoration never overwrites an unrelated arrival");
			}
		}

	}

	struct EditAccess
	{
		static void prepare(TaskEdit& task, const std::filesystem::path& path, const files::DecodedImage& image)
		{
			task.targets_ = {path, path.parent_path() / L"next.png"};
			task.set_photo(path);
			task.source_ = image;
			task.sourceSnapshot_ = files::snapshot_file(path);
			task.sourceDigest_ = files::file_digest(path);
			task.edits_.brightness = 20;
		}

		static bool write(TaskEdit& task, const std::filesystem::path& path, const bool inPlace)
		{
			return task.save_to(path, inPlace);
		}

		static bool dirty(const TaskEdit& task) { return task.dirty(); }
		static const std::filesystem::path& path(const TaskEdit& task) { return task.path_; }
		static void lose_decode(TaskEdit& task) { task.source_ = {}; }
		static bool next(TaskEdit& task) { return task.step_photo(1, true); }
		static bool offers_webp(TaskEdit& task)
		{
			task.build_controls();
			return std::ranges::count_if(task.panel_.controls(), [](const auto& control)
			{ return control.label.find(L"WebP") != std::wstring::npos; }) == 2;
		}
		static ui::ControlPanel& panel(TaskEdit& task) { return task.panel_; }
		static int darks(const TaskEdit& task) { return task.edits_.darks; }
		static bool is_comparing(const TaskEdit& task) { return task.holdingCompare_; }
		static app::recti comparison_handle(const TaskEdit& task) { return task.compareHandleBounds_; }
	};

	namespace
	{
		void test_image_edits(Reporter& reporter)
		{
			reporter.section(L"edits::ImageEdits geometry");
			constexpr app::sizei source{400, 300};
			edits::ImageEdits value;
			reporter.check(value.empty() && !value.is_irreversible(),
			               L"a default stack is the identity and needs no backup");
			reporter.check(app::sizei{edits::transformed_size(source, value)} == source,
			               L"no rotation keeps the frame it was given");
			value.rotation = 1;
			reporter.check(app::sizei{edits::transformed_size(source, value)} == app::sizei{300, 400},
			               L"a quarter turn swaps the sides");
			value.rotation = 2;
			reporter.check(app::sizei{edits::transformed_size(source, value)} == source,
			               L"a half turn keeps the sides");
			value.rotation = 3;
			reporter.check(app::sizei{edits::transformed_size(source, value)} == app::sizei{300, 400},
			               L"three quarter turns swap the sides");
			value.rotation = 4;
			reporter.check(app::sizei{edits::transformed_size(source, value)} == source && !value.has_rotation(),
			               L"four quarter turns are the identity");

			value = {};
			app::recti bounds = edits::crop_bounds(source, value);
			reporter.check(bounds.x == 0 && bounds.y == 0 && bounds.width == 400 && bounds.height == 300,
			               L"an unstraightened photo crops to its whole frame");
			for (const int tenths : {-100, -55, -1, 1, 37, 100})
			{
				value.straighten = tenths;
				bounds = edits::crop_bounds(source, value);
				reporter.check(bounds.width > 0 && bounds.height > 0 && bounds.width <= 400 && bounds.height <= 300 &&
				                   bounds.x >= 0 && bounds.y >= 0 && bounds.right() <= 400 && bounds.bottom() <= 300,
				               L"a straightened crop stays inside the picture at every angle");
			}
			value.straighten = 100;
			const app::recti tilted = edits::crop_bounds(source, value);
			reporter.check(tilted.width < 400 && tilted.height < 300, L"straightening shrinks the usable rectangle");
			reporter.check(std::abs(tilted.x * 2 + tilted.width - 400) <= 1 &&
			                   std::abs(tilted.y * 2 + tilted.height - 300) <= 1,
			               L"the usable rectangle stays centred in the frame");

			value = {};
			value.crop = static_cast<::core::recti>(app::recti{10, 10, 1000, 1000});
			const app::recti clamped = edits::effective_crop(source, value);
			reporter.check(clamped.width == 400 && clamped.height == 300,
			               L"a crop larger than the picture is pulled back inside it");

			bool cornersInside = true;
			for (const auto size : {app::sizei{400, 300}, app::sizei{301, 400}, app::sizei{17, 129}, app::sizei{4, 3}})
				for (const int angle : {-100, -55, -1, 1, 37, 100})
					for (int turn = 0; turn < 4; ++turn)
					{
						edits::ImageEdits geometry;
						geometry.straighten = angle;
						geometry.rotation = turn;
						const app::sizei frame = edits::transformed_size(size, geometry);
						const app::recti crop = edits::crop_bounds(size, geometry);
						const double cx = (frame.width - 1) * 0.5;
						const double cy = (frame.height - 1) * 0.5;
						const double radians = angle * 0.1 * 3.14159265358979323846 / 180.0;
						for (const int y : {crop.y, crop.bottom() - 1})
							for (const int x : {crop.x, crop.right() - 1})
							{
								const double sx = cx + (x - cx) * std::cos(radians) + (y - cy) * std::sin(radians);
								const double sy = cy - (x - cx) * std::sin(radians) + (y - cy) * std::cos(radians);
								cornersInside = cornersInside && crop.width > 0 && crop.height > 0 && sx >= -1e-8 &&
								                sy >= -1e-8 && sx <= frame.width - 1 + 1e-8 &&
								                sy <= frame.height - 1 + 1e-8;
							}
					}
			reporter
				.check(cornersInside,
			           L"every crop corner inverse-maps between real pixel centres, including narrow and odd frames");

			files::DecodedImage previewImage;
			previewImage.width = 400;
			previewImage.height = 300;
			previewImage.originalWidth = 4000;
			previewImage.originalHeight = 3000;
			previewImage.pixels.assign(400 * 300, 0xff123456u);
			edits::PreviewSource cache;
			reporter.check(cache.update(previewImage, {200, 150}) && cache.image().width == 200 &&
			                   cache.image().originalWidth == 4000,
			               L"the preview scales pixels but retains full-resolution dimensions");
			const auto* retained = cache.image().pixels.data();
			reporter.check(!cache.update(previewImage, {200, 150}) && cache.image().pixels.data() == retained,
			               L"unchanged pane dimensions reuse the retained scaled source");
			reporter.check(cache.update(previewImage, {100, 100}) && cache.image().width == 100 &&
			                   cache.image().height == 75,
			               L"a changed pane rebuilds the scaled source with its aspect ratio");
			cache.reset();
			reporter.check(cache.update(previewImage, {100, 100}),
			               L"loading a different photo invalidates the scaled source even at the same pane size");

			value = {};
			value.rotation = 1;
			value.crop = static_cast<::core::recti>(app::recti{30, 40, 120, 200});
			const auto scaled = edits::scaled_edits(value, {400, 300}, {100, 75});
			reporter.check(rect_equals(scaled.crop, {7, 10, 30, 50}),
			               L"preview crop coordinates scale in the rotated frame, not the original orientation");
		}

		void test_image_edit_pixels(Reporter& reporter)
		{
			reporter.section(L"edits::apply");
			files::DecodedImage photo;
			photo.width = 4;
			photo.height = 3;
			photo.originalWidth = 4;
			photo.originalHeight = 3;
			photo.pixels.resize(12);
			for (size_t index = 0; index < photo.pixels.size(); ++index)
				photo.pixels[index] = 0xff000000u | static_cast<std::uint32_t>(index) * 0x00010203u;

			const edits::ImageEdits identity;
			const auto untouched = edits::apply(photo, identity);
			reporter.check(untouched.width == 4 && untouched.height == 3 && untouched.pixels == photo.pixels,
			               L"an identity stack leaves every pixel bit-identical");

			edits::ImageEdits quarter;
			quarter.rotation = 1;
			auto turned = photo;
			for (int turn = 0; turn < 4; ++turn) turned = edits::apply(turned, quarter);
			reporter.check(turned.width == 4 && turned.height == 3 && turned.pixels == photo.pixels,
			               L"four quarter turns return the original pixels exactly");

			const auto once = edits::apply(photo, quarter);
			reporter.check(once.width == 3 && once.height == 4, L"one quarter turn transposes the picture");
			reporter.check(once.pixels[0] == photo.pixels[8], L"a clockwise turn puts the bottom-left pixel top-left");

			edits::ImageEdits cropped;
			cropped.crop = static_cast<::core::recti>(app::recti{1, 1, 2, 2});
			const auto cut = edits::apply(photo, cropped);
			reporter.check(cut.width == 2 && cut.height == 2 && cut.pixels[0] == photo.pixels[5],
			               L"a crop takes exactly the reviewed rectangle");

			for (const auto control :
			     {&edits::ImageEdits::brightness, &edits::ImageEdits::contrast, &edits::ImageEdits::darks,
			      &edits::ImageEdits::midtones, &edits::ImageEdits::lights, &edits::ImageEdits::saturation,
			      &edits::ImageEdits::vibrance, &edits::ImageEdits::temperature, &edits::ImageEdits::tint})
			{
				edits::ImageEdits colour;
				auto pixels = photo.pixels;
				edits::apply_color(pixels, colour);
				reporter.check(pixels == photo.pixels, L"every colour control at zero is a no-op");
				for (const int extreme : {-100, 100})
				{
					auto extremePixels = photo.pixels;
					colour.*control = extreme;
					edits::apply_color(extremePixels, colour);
					reporter.check(std::ranges::all_of(extremePixels, [](const std::uint32_t pixel)
					{ return (pixel & 0xff000000u) == 0xff000000u; }),
					               L"a colour control at its extreme keeps the alpha channel");
				}
			}

			// Clamping, not wrapping: a channel pushed past the end stops at the end.
			const auto channels = [](const std::uint32_t pixel)
			{
				return std::array{pixel & 0xff, pixel >> 8 & 0xff, pixel >> 16 & 0xff};
			};
			files::DecodedImage extremes;
			extremes.width = 2;
			extremes.height = 1;
			extremes.pixels = {0xff000000u, 0xffffffffu};
			for (const int direction : {-100, 100})
			{
				edits::ImageEdits colour;
				colour.brightness = direction;
				auto moved = photo.pixels;
				edits::apply_color(moved, colour);
				bool ordered = true;
				for (size_t index = 0; index < moved.size(); ++index)
				{
					const auto after = channels(moved[index]);
					const auto before = channels(photo.pixels[index]);
					for (size_t channel = 0; channel < after.size(); ++channel)
						ordered = ordered && (direction > 0 ? after[channel] >= before[channel]
						                                    : after[channel] <= before[channel]);
				}
				reporter.check(ordered, L"full brightness only ever moves a channel towards its own limit");

				auto ends = extremes.pixels;
				edits::apply_color(ends, colour);
				reporter.check(direction > 0 ? ends[1] == 0xffffffffu : ends[0] == 0xff000000u,
				               L"a channel already at its limit stays there rather than wrapping");
			}

			edits::ImageEdits straightened;
			straightened.straighten = 50;
			const auto warped = edits::apply(photo, straightened, false);
			reporter.check(warped.width == 4 && warped.height == 3, L"a warp keeps the frame it was given");
			const auto saved = edits::apply(photo, straightened);
			reporter.check(saved.width <= 4 && saved.height <= 3 && saved.width > 0,
			               L"saving a straightened photo crops the emptied corners away");
			reporter.check(std::ranges::all_of(saved.pixels, [](const auto pixel) { return (pixel >> 24) == 255; }),
			               L"the final straightened crop contains no partly transparent corner pixels");

			files::DecodedImage alpha;
			alpha.width = 16;
			alpha.height = 16;
			alpha.pixels.assign(256, 0x00ff0000u);
			for (int y = 0; y < 16; ++y)
				for (int x = 0; x < 8; ++x) alpha.pixels[static_cast<size_t>(y) * 16 + x] = 0xff0000ffu;
			const auto alphaWarp = edits::apply(alpha, straightened, false);
			reporter.check(std::ranges::all_of(alphaWarp.pixels, [](const auto pixel)
			{ return (pixel >> 24) == 0 || (pixel & 0x00ffffffu) == 0x000000ffu; }),
			               L"straightening interpolates alpha-weighted colour without bleeding invisible red pixels");
			edits::PreviewSource alphaPreview;
			alphaPreview.update(alpha, {3, 3});
			reporter.check(std::ranges::all_of(alphaPreview.image().pixels, [](const auto pixel)
			{ return (pixel >> 24) == 0 || (pixel & 0x00ffffffu) == 0x000000ffu; }),
			               L"scaled previews do not bleed invisible colour into translucent pixels");

			auto malformed = photo;
			malformed.pixels.resize(1);
			reporter.check(edits::apply(malformed, quarter).pixels.empty(),
			               L"an incomplete pixel buffer is rejected before rotate or crop reads it");
		}

		void test_auto_adjustments(Reporter& reporter)
		{
			reporter.section(L"edits::auto_straighten / auto_color");

			// A tilt the recovered angle has to undo. The sample point is rotated rather than the
			// picture, so the bands stay hard edged instead of being resampled into gradients: a
			// button whose vote always lands in the zero bucket is a button that does nothing.
			for (const int tenths : {-30, -15, 15, 30})
			{
				files::DecodedImage banded;
				banded.width = 320;
				banded.height = 240;
				banded.originalWidth = 320;
				banded.originalHeight = 240;
				banded.pixels.resize(static_cast<size_t>(320) * 240);
				const double angle = tenths / 10.0 * 3.14159265358979323846 / 180.0;
				const double cosine = std::cos(angle);
				const double sine = std::sin(angle);
				for (int y = 0; y < 240; ++y)
					for (int x = 0; x < 320; ++x)
					{
						const double distance = -(x - 160.0) * sine + (y - 120.0) * cosine;
						const auto band = static_cast<int>(std::floor(distance / 16.0));
						const std::uint32_t level = band & 1 ? 230 : 25;
						banded.pixels[static_cast<size_t>(y) * 320 + x] = 0xff000000u | level << 16 | level << 8 |
						                                                  level;
					}
				edits::ImageEdits recovered;
				reporter.check(edits::auto_straighten(banded, recovered),
				               L"a picture full of straight edges can be straightened automatically");
				reporter.check(recovered.straighten != 0 && std::abs(recovered.straighten + tenths) <= 3,
				               L"auto straighten recovers a known tilt to within a third of a degree");
			}

			files::DecodedImage flat;
			flat.width = 32;
			flat.height = 32;
			flat.pixels.assign(static_cast<size_t>(32) * 32, 0xff808080u);
			edits::ImageEdits untouched;
			reporter.check(!edits::auto_straighten(flat, untouched) && untouched.straighten == 0,
			               L"a picture with no edges is refused rather than tilted at random");

			// The curve stretches about mid grey and adds brightness after it, so the offset that
			// carries the midpoint up has to be scaled by the contrast gain. Without that factor an
			// underexposed picture came back underexposed by exactly the gain.
			files::DecodedImage dim;
			dim.width = 64;
			dim.height = 64;
			dim.originalWidth = 64;
			dim.originalHeight = 64;
			dim.pixels.resize(static_cast<size_t>(64) * 64);
			for (int y = 0; y < 64; ++y)
				for (int x = 0; x < 64; ++x)
				{
					const auto level = static_cast<std::uint32_t>(10 + x * 145 / 63);
					dim.pixels[static_cast<size_t>(y) * 64 + x] = 0xff000000u | level << 16 | level << 8 | level;
				}
			edits::ImageEdits lifted;
			reporter.check(edits::auto_color(dim, lifted), L"auto colour reads the picture's histogram");
			reporter.check(lifted.contrast > 0 && lifted.contrast < 100,
			               L"an underexposed ramp asks for contrast the slider can actually give");
			reporter.check(lifted.brightness > 0, L"an underexposed picture is asked to be brighter");
			auto corrected = dim.pixels;
			edits::apply_color(corrected, lifted);
			double mean = 0;
			for (const std::uint32_t pixel : corrected) mean += pixel >> 8 & 0xff;
			mean /= corrected.size();
			reporter.check(mean > 112 && mean < 144, L"auto colour carries an underexposed picture to mid grey");

			// Grey-world balance: a blue cast comes back closer to neutral, not further from it.
			files::DecodedImage cast;
			cast.width = 32;
			cast.height = 32;
			cast.pixels.assign(static_cast<size_t>(32) * 32, 0xff4080c0u);
			edits::ImageEdits balanced;
			edits::auto_color(cast, balanced);
			reporter.check(balanced.temperature > 0, L"a blue cast asks for a warmer temperature");
			edits::ImageEdits temperatureOnly;
			temperatureOnly.temperature = balanced.temperature;
			auto neutral = cast.pixels;
			edits::apply_color(neutral, temperatureOnly);
			const int beforeGap = static_cast<int>(0xc0) - static_cast<int>(0x40);
			const int afterGap = std::abs(static_cast<int>(neutral[0] & 0xff) -
			                              static_cast<int>(neutral[0] >> 16 & 0xff));
			reporter.check(afterGap < beforeGap, L"the balance closes the cast rather than widening it");

			edits::ImageEdits nothing;
			files::DecodedImage empty;
			reporter.check(!edits::auto_color(empty, nothing) && !edits::auto_straighten(empty, nothing),
			               L"an empty picture leaves every control alone");
			auto malformed = flat;
			malformed.pixels.resize(1);
			reporter.check(!edits::auto_color(malformed, nothing) && !edits::auto_straighten(malformed, nothing),
			               L"automatic adjustments reject truncated image buffers");

			auto invisible = dim;
			for (auto& pixel : invisible.pixels) pixel &= 0x00ffffffu;
			nothing.brightness = 17;
			nothing.straighten = 12;
			reporter.check(!edits::auto_color(invisible, nothing) && nothing.brightness == 17 &&
			                   !edits::auto_straighten(invisible, nothing) && nothing.straighten == 12,
			               L"invisible colours neither bias the histogram nor manufacture straightening edges");

			files::DecodedImage single;
			single.width = single.height = 1;
			single.pixels = {0xff808080u};
			nothing.contrast = 60;
			reporter.check(edits::auto_color(single, nothing) && nothing.contrast == 0 && nothing.brightness == 0,
			               L"a one-pixel neutral histogram has no invented zero percentile or stale contrast");

			auto redRamp = dim;
			for (size_t index = 0; index < redRamp.pixels.size(); ++index)
				redRamp.pixels[index] = 0xff005000u | static_cast<std::uint32_t>(index % 256) << 16;
			edits::ImageEdits lumaAdjustment;
			reporter.check(
				edits::auto_color(redRamp, lumaAdjustment) && lumaAdjustment.contrast > 0,
				L"auto colour measures luminance rather than mistaking a constant green channel for a flat image");
		}

		void test_edit_naming(Reporter& reporter)
		{
			reporter.section(L"Save as naming");
			reporter.check(work::run_waiting([] { return true; }),
			               L"waiting for a save joins a successful worker without requiring a UI completion message");
			reporter.check(!work::run_waiting([] { return false; }), L"waiting for a save propagates a failed result");
			reporter.check(!work::run_waiting([]() -> bool { throw std::runtime_error("save failed"); }) &&
			                   work::run_waiting([] { return true; }),
			               L"a worker exception fails the save without stranding completion or retiring the queue");
			std::error_code error;
			const auto root = system_fixtures::fixture_folder(L"iw30-edit-tests");
			if (root.empty())
			{
				reporter.check(false, L"the edit fixture directory can be reserved");
				return;
			}
			std::filesystem::create_directories(root, error);
			if (error)
			{
				reporter.check(false, L"the edit fixture directory can be created");
				return;
			}
			const auto write = [&root](const std::wstring& name)
			{
				std::ofstream(root / name, std::ios::binary).put('x');
			};
			write(L"photo.jpg");
			reporter.check(proposed_edit_path(root / L"photo.jpg").filename() == L"photo-edit.jpg",
			               L"Save as proposes a sibling ending in -edit");
			write(L"photo-edit.jpg");
			reporter.check(proposed_edit_path(root / L"photo.jpg").filename() == L"photo-edit 2.jpg",
			               L"an occupied -edit name moves on to -edit 2");
			write(L"photo-edit 2.jpg");
			reporter.check(proposed_edit_path(root / L"photo.jpg").filename() == L"photo-edit 3.jpg",
			               L"Save as never proposes an existing name");

			// A save over a reviewed file keeps the one it replaces under libdesktop's name for it: the first free of
			// -original, -original (2) and on, and a hidden file's hidden too.
			if (file_identities_known())
			{
				const files::DecodedImage pixel{1, 1, {0xff000000}, 1, 1};
				const auto keep = [&pixel](const std::filesystem::path& path)
				{
					std::filesystem::path kept;
					const auto reviewed = files::snapshot_file(path);
					return reviewed && files::save_image(pixel, path, files::ImageSaveFormat::png, {}, true, {},
					                                     reviewed, &kept)
					           ? kept.filename()
					           : std::filesystem::path{};
				};
				reporter.check(keep(root / L"photo.jpg") == L"photo-original.jpg" &&
				                   keep(root / L"photo.jpg") == L"photo-original (2).jpg",
				               L"a save over a photo keeps it beside it, never over an original kept before");
				write(L".hidden");
				reporter.check(keep(root / L".hidden") == L".hidden-original",
				               L"and keeps a hidden file under a hidden name");
			}
			else skip_without_identities(L"Originals kept by a save");
			reporter.check(proposed_edit_path({}).empty(), L"an empty source never proposes an unrelated -edit file");
			std::filesystem::create_directories(root / L"folder-edit.png", error);
			reporter.check(proposed_edit_path(root / L"folder.png").filename() == L"folder-edit 2.png",
			               L"Save as also skips directories with the proposed filename");
			const auto identityPath = root / L"identity.dat";
			std::ofstream(identityPath, std::ios::binary) << "same";
			const auto identity = files::snapshot_file(identityPath);
			const auto timestamp = std::filesystem::last_write_time(identityPath);
			std::filesystem::rename(identityPath, root / L"old-identity.dat", error);
			std::ofstream(identityPath, std::ios::binary) << "same";
			std::filesystem::last_write_time(identityPath, timestamp, error);
			const bool identities = file_identities_known();
			if (identities)
				reporter
					.check(identity && !files::matches_snapshot(identityPath, *identity),
				           L"a replacement source is detected even when its size and modification time are unchanged");
			else skip_without_identities(L"Photo Edit saves over and beside a reviewed photo");

			files::DecodedImage image;
			image.width = 20;
			image.height = 12;
			image.originalWidth = 20;
			image.originalHeight = 12;
			image.pixels.assign(20 * 12, 0xff405060u);
			const auto source = root / L"source.png";
			const bool sourceSaved = files::save_image(image, source, files::ImageSaveFormat::png);
			reporter.check(sourceSaved, L"the edit save fixture can be encoded");
			if (sourceSaved)
			{
				bool checkedAtCommit = false;
				auto changed = image;
				changed.pixels.assign(changed.pixels.size(), 0xffabcdefu);
				if (identities)
					reporter.check(!files::save_image(changed, source, files::ImageSaveFormat::png, {}, true,
					                                  [&]
					{
						checkedAtCommit = true;
						return false;
					}) && checkedAtCommit &&
					                   files::load_image(source).pixels == image.pixels,
					               L"a rejected final commit leaves the previous encoded image intact");
				const auto racedDestination = root / L"arrived-during-save.png";
				reporter.check(!files::save_image(image, racedDestination, files::ImageSaveFormat::png, {}, false,
				                                  [&]
				{
					std::ofstream(racedDestination, std::ios::binary) << "new arrival";
					return true;
				}) && std::filesystem::file_size(racedDestination) == 11,
				               L"an unreviewed destination created during encoding is never replaced");
				const auto beforeChange = files::snapshot_file(source);
				if (identities)
					reporter.check(beforeChange &&
					                   !files::save_image(changed, source, files::ImageSaveFormat::png, {}, true,
					                                      [&]
					{
						std::filesystem::last_write_time(source,
						                                 std::filesystem::last_write_time(source) +
						                                     std::chrono::seconds(5),
						                                 error);
						return files::matches_snapshot(source, *beforeChange);
					}) && files::load_image(source).pixels == image.pixels,
					               L"a source changed immediately before replacement refuses the encoded edit");
				const auto editorPane = make_task<TaskEdit>();
				auto& editor = editorPane->host();
				EditAccess::prepare(editor, source, image);
				const auto formats = files::writable_image_formats();
				const bool webpAvailable = std::ranges::find(formats, files::ImageSaveFormat::webp) != formats.end();
				const auto optionsEditorPane = make_task<TaskEdit>();
				auto& optionsEditor = optionsEditorPane->host();
				EditAccess::prepare(optionsEditor, source, image);
				reporter.check(EditAccess::offers_webp(optionsEditor) == webpAvailable,
				               L"WebP quality and lossless controls appear only when a runtime encoder is available");
				if (!webpAvailable)
					reporter.check(
						!EditAccess::write(editor, root / L"unavailable.webp", false) &&
							!std::filesystem::exists(root / L"unavailable.webp", error),
						L"an unavailable WebP encoder refuses the save without writing another format under its extension");
				reporter.check(!EditAccess::write(editor, source, false) && EditAccess::dirty(editor) &&
				                   paths::equal(EditAccess::path(editor), source),
				               L"Save as cannot select the original file and leaves its draft and target intact");
				reporter.check(!EditAccess::write(editor, root / L"wrong.gif", false) &&
				                   !std::filesystem::exists(root / L"wrong.gif", error),
				               L"an unrecognised extension never receives silently encoded PNG pixels");

				const auto reviewedTime = std::filesystem::last_write_time(source);
				const auto replacedSource = root / L"replaced-source.png";
				std::filesystem::rename(source, replacedSource, error);
				const auto copiedSource = files::copy_file_to(replacedSource, source, false);
				std::filesystem::last_write_time(source, reviewedTime, error);
				reporter.check(
					!copiedSource && !error && !EditAccess::write(editor, source, true) && EditAccess::dirty(editor) &&
						paths::equal(EditAccess::path(editor), source) &&
						!std::filesystem::exists(root / L"source-original.png", error),
					L"replacing the source with identical bytes and time still vetoes Save without losing or navigating the draft");
				EditAccess::prepare(editor, source, image);
				std::filesystem::last_write_time(source,
				                                 std::filesystem::last_write_time(source) + std::chrono::seconds(5),
				                                 error);
				reporter.check(!EditAccess::write(editor, source, true) && EditAccess::dirty(editor) &&
				                   !std::filesystem::exists(root / L"source-original.png", error),
				               L"a changed source refuses save before creating a backup and keeps the draft");

				EditAccess::prepare(editor, source, image);
				std::filesystem::permissions(source, std::filesystem::perms::owner_read,
				                             std::filesystem::perm_options::replace, error);
				reporter.check(!error && !EditAccess::write(editor, source, true) && EditAccess::dirty(editor),
				               L"a read-only source cannot be replaced by an in-place edit");
				std::filesystem::permissions(source, std::filesystem::perms::owner_all,
				                             std::filesystem::perm_options::replace, error);
				EditAccess::prepare(editor, source, image);
				if (identities)
				{
					reporter.check(EditAccess::write(editor, source, true),
					               L"a valid in-place edit writes with default backup protection");
					const auto original = files::load_image(root / L"source-original.png");
					reporter.check(original.width == 20 && original.height == 12 && original.pixels == image.pixels,
					               L"the original backup contains the unchanged full-resolution source pixels");
				}

				auto preview = image;
				preview.width = preview.height = 2;
				preview.pixels.resize(4);
				EditAccess::prepare(editor, source, preview);
				const auto destination = root / L"full-edit.png";
				if (identities)
				{
					reporter.check(EditAccess::write(editor, destination, false),
					               L"Save as renders from the source file rather than the small preview");
					const auto full = files::load_image(destination);
					reporter.check(full.width == 20 && full.height == 12,
					               L"saved output retains full resolution when the preview is only two pixels wide");
				}

				const auto invalid = root / L"invalid.png";
				std::ofstream(invalid, std::ios::binary) << "not an image";
				EditAccess::prepare(editor, invalid, preview);
				reporter.check(!EditAccess::write(editor, root / L"invalid-edit.png", false) &&
				                   EditAccess::dirty(editor) &&
				                   !std::filesystem::exists(root / L"invalid-edit.png", error),
				               L"a failed full decode never saves the scaled preview or discards the draft");
				EditAccess::lose_decode(editor);
				reporter.check(!EditAccess::next(editor) && EditAccess::dirty(editor) &&
				                   paths::equal(EditAccess::path(editor), invalid),
				               L"Save and open next cannot advance when a dirty photo is not available to save");
				editor.set_photo(destination);
				reporter.check(paths::equal(EditAccess::path(editor), destination),
				               L"a newly saved path cannot be replaced by the first old selector item");
			}

			// A two-page TIFF renders a usable preview but cannot be written back as a single photo.
			libfiles::decoded_document document;
			document.info.width = document.info.height = 2;
			document.info.storage = libfiles::document_storage::bgra32;
			document.info.bits_per_pixel = 32;
			document.info.frames = 2;
			libfiles::decoded_frame frame;
			frame.width = frame.height = 2;
			frame.storage = document.info.storage;
			frame.stride = 8;
			frame.pixels = {0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255};
			document.frames.push_back(frame);
			frame.pixels = {0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255};
			document.frames.push_back(std::move(frame));
			const auto tiff = libfiles::encode_document(document, libfiles::image_format::tiff);
			reporter.check(tiff.success, L"the two-page TIFF fixture can be encoded");

			// Two APNG frames; WIC opens the default image but does not expose the animation.
			constexpr unsigned char apng[] = {
				0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00,
				0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01, 0x08, 0x02, 0x00, 0x00, 0x00, 0x7b, 0x40, 0xe8, 0xdd, 0x00,
				0x00, 0x00, 0x08, 0x61, 0x63, 0x54, 0x4c, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0xf3, 0x8d,
				0x93, 0x70, 0x00, 0x00, 0x00, 0x1a, 0x66, 0x63, 0x54, 0x4c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
				0x02, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x03,
				0x00, 0x00, 0xf6, 0xf8, 0x8d, 0xf6, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63,
				0xf8, 0xcf, 0xc0, 0x00, 0x44, 0x00, 0x08, 0xfe, 0x01, 0xff, 0xc6, 0x9e, 0x79, 0xf7, 0x00, 0x00, 0x00,
				0x1a, 0x66, 0x63, 0x54, 0x4c, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01,
				0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x03, 0x00, 0x00, 0x6d, 0x8b, 0x67,
				0x22, 0x00, 0x00, 0x00, 0x11, 0x66, 0x64, 0x41, 0x54, 0x00, 0x00, 0x00, 0x02, 0x78, 0x9c, 0x63, 0x60,
				0xf8, 0xcf, 0x00, 0x44, 0x00, 0x07, 0x00, 0x01, 0xff, 0x73, 0xa7, 0xee, 0xa8, 0x00, 0x00, 0x00, 0x00,
				0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
			};
			const auto testMultiImage = [&](const wchar_t* name, const std::span<const unsigned char> bytes)
			{
				const auto path = root / name;
				std::ofstream(path, std::ios::binary)
					.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
				const auto preview = files::load_image(path);
				if (preview.pixels.empty())
				{
					reporter.check(false, L"the multi-image fixture has a decodable first frame");
					return;
				}
				const auto editorPane = make_task<TaskEdit>();
				auto& editor = editorPane->host();
				EditAccess::prepare(editor, path, preview);
				reporter.check(!EditAccess::write(editor, path, true) && EditAccess::dirty(editor),
				               L"in-place Save refuses to discard additional pages or frames");
				auto copy = root / path.stem();
				copy += L"-copy.png";
				if (identities)
					reporter.check(EditAccess::write(editor, copy, false) && !files::load_image(copy).pixels.empty(),
					               L"Save as can write a single-frame copy");
				std::ifstream original(path, std::ios::binary);
				const std::vector<unsigned char> untouched(std::istreambuf_iterator<char>(original), {});
				reporter.check(std::ranges::equal(untouched, bytes),
				               L"all frames remain in the byte-identical original");
			};
			if (tiff.success)
			{
				testMultiImage(L"two-pages.tif", tiff.data);
				testMultiImage(L"mislabeled.png", tiff.data);
			}
			testMultiImage(L"animation.png", apng);
			constexpr std::uint16_t pixels16[]{0xf123, 0x4010, 0x2050, 0xffff, 0x1050, 0x2060, 0xfff0, 0xffff};
			const libfiles::image_view highDepth{reinterpret_cast<const std::uint8_t*>(pixels16), sizeof(pixels16), 2,
			                                     1, libfiles::pixel_format::rgbx16};
			const auto deepPng = libfiles::encode_png(highDepth, {});
			reporter.check(deepPng && !deepPng->data.empty(), L"the 16-bit PNG fixture can be encoded");
			if (deepPng && !deepPng->data.empty()) testMultiImage(L"16-bit.png", deepPng->data);
			std::filesystem::remove_all(root, error);
		}

		// Ten pixels a character and sixteen a line, keeping every text and fill it is asked to draw.
		struct RecordingDraw final : ::ui::test::recording_draw_context
		{
			RecordingDraw() : recording_draw_context(core::recti{0, 0, 10000, 10000})
			{
				metrics.char_width = 10;
				metrics.char_height = 16;
			}

			static int width(const std::wstring_view value) { return static_cast<int>(value.size()) * 10; }

			const text_draw* find_text(const std::wstring_view value) const
			{
				const auto wanted = desktop::utf8(value);
				const auto found = std::ranges::find_if(texts, [&wanted](const text_draw& entry)
				{ return entry.text == wanted; });
				return found == texts.end() ? nullptr : &*found;
			}

			// A text drawn that ends as given: what a shortened cell leaves of its value.
			const text_draw* find_ending(const std::wstring_view value) const
			{
				const auto wanted = desktop::utf8(value);
				const auto found = std::ranges::find_if(texts, [&wanted](const text_draw& entry)
				{ return entry.text.ends_with(wanted); });
				return found == texts.end() ? nullptr : &*found;
			}

			std::optional<core::color> fill_of(const app::recti bounds) const
			{
				const auto found = std::ranges::find_if(fills, [bounds](const rect_fill& entry)
				{ return rect_equals(entry.rect, bounds); });
				return found == fills.end() ? std::nullopt : std::optional<core::color>(found->color);
			}
		};

		// What a path cell shows once shortened for its column: the folders' start, "...", and the whole file name.
		std::wstring shortened_tail(const std::filesystem::path& path)
		{
			const auto text = path.wstring();
			const auto slash = text.find_last_of(L"\\/");
			return slash == std::wstring::npos ? text : L"..." + text.substr(slash);
		}

		// The window's bars: the title bar's history, address and buttons, and the status bar under the body.
		void test_window_bars(Reporter& reporter)
		{
			reporter.section(L"Title and status bars");
			MainWindowAccess host;
			reporter.check(host.create(), L"the bar test window is created");
			const auto& title = host.title_bar();
			const auto& status = host.status_bar();
			const auto body = host.center_bounds();
			reporter.check(!title->bounds.is_empty() && title->bounds.top <= 1 && !status->bounds.is_empty() &&
			                   status->bounds.bottom >= host.root->bounds.height() - 1 &&
			                   title->bounds.bottom <= body.y && status->bounds.top >= body.bottom(),
			               L"the title bar tops the window and the status bar ends it, the body between them");
			const auto wide = title->arrangement();
			const auto* const wideLeading = wide.leading.get();
			const auto* const wideTrailing = wide.trailing.get();
			const auto has = [](const ::ui::toolbar* const bar, const std::string_view id)
			{
				return bar && std::ranges::any_of(bar->buttons(), [id](const auto& button)
				{ return command_id(button.command) == id; });
			};
			const auto visibleCount = [](const ::ui::toolbar* const bar) -> size_t
			{
				if (!bar) return 0;
				return static_cast<size_t>(
					std::ranges::count_if(bar->buttons(), [](const auto& button) { return button.visible; }));
			};
			reporter.check(!wide.address.is_empty() && wideLeading && visibleCount(wideLeading) == 4 &&
			                   has(wideLeading, "new_version") && wideTrailing && wideTrailing->buttons().size() == 2 &&
			                   has(wideTrailing, "favorite") && has(wideTrailing, "open_folder") &&
			                   !wide.caption.is_empty(),
			               L"a wide window shows the history, the address, Favorite, Open folder and the caption "
			               L"buttons, keeping the update lightbulb hidden while up to date");
			reporter.check(!has(wideLeading, "folder_tree") && !has(wideTrailing, "folder_tree"),
			               L"the folder tree's button is the side bar's alone, not the title bar's");
			const auto& captionBar = host.caption_bar();
			const auto& mainMenuBar = host.main_menu_bar();
			reporter.check(!wide.menu.is_empty() && wide.menu.left > wide.trailing_bounds.right &&
			                   wide.menu.right < wide.caption.left && mainMenuBar && has(mainMenuBar.get(), "menu") &&
			                   !has(captionBar.get(), "menu") &&
			                   mainMenuBar->buttons().front().command->icon == icon_index::more &&
			                   mainMenuBar->buttons().front().command->tooltip_text == "Settings and more" &&
			                   ::ui::accelerator_text(*mainMenuBar->buttons().front().command).find('F') !=
			                       std::string::npos,
			               L"\"...\" opens the main menu beside Open folder, near the address");
			reporter.check(host.window->breadcrumbs()->bounds == wide.address,
			               L"the breadcrumbs fill the address box in place of an edit");
			host.resize({0, 0, 600, 400});
			const auto narrow = title->arrangement();
			const auto* const narrowLeading = narrow.leading.get();
			const auto* const narrowTrailing = narrow.trailing.get();
			reporter.check(
				narrowLeading && visibleCount(narrowLeading) == 1 && has(narrowLeading, "new_version") &&
					narrowTrailing && narrowTrailing->buttons().size() == 2 && has(narrowTrailing, "favorite") &&
					has(narrowTrailing, "open_folder") && !narrow.address.is_empty() && !narrow.menu.is_empty() &&
					!narrow.caption.is_empty(),
				L"a narrow window keeps Back, the address, Favorite, Open folder and \"...\", giving up the rest");
			host.set_update_state(true, "99.0.0.0", 0, false);
			const auto narrowUpdate = title->arrangement();
			reporter.check(narrowUpdate.leading && visibleCount(narrowUpdate.leading.get()) == 2,
			               L"even a narrow window shows the update lightbulb beside Back when a new version exists");
			host.set_update_state(true, IW30_VERSION, 0, false);
			host.set_fullscreen(true);
			reporter.check(!host.bars_shown() && title->bounds.is_empty() && status->bounds.is_empty() &&
			                   host.center_bounds().y == 0,
			               L"full screen gives the whole window to the picture");
			host.set_fullscreen(false);
			reporter.check(host.bars_shown() && !title->bounds.is_empty(), L"leaving full screen brings the bars back");
		}

		void test_updates(Reporter& reporter)
		{
			reporter.section(L"Update checks");
			reporter.check(updates::parse_version("3.0.0.8") == updates::Version{3, 0, 0, 8} &&
			                   updates::parse_version(" v3.0.10 ") == updates::Version{3, 0, 10, 0} &&
			                   !updates::parse_version("") && !updates::parse_version("3.0.bad") &&
			                   !updates::parse_version("1.2.3.4.5"),
			               L"version parser accepts 1-4 dotted numbers and rejects malformed strings");
			reporter.check(updates::is_newer_version("3.0.0.10", "3.0.0.9") &&
			                   updates::is_newer_version("3.1.0.0", "3.0.9.99") &&
			                   !updates::is_newer_version("3.0.0.8", "3.0.0.8") &&
			                   !updates::is_newer_version("3.0.0.7", "3.0.0.8") &&
			                   !updates::is_newer_version("bad", "3.0.0.8"),
			               L"version comparison orders components numerically and never downgrades");

			const auto setupFor = [](const ::platform::machine_arch machine)
			{
				return std::string(updates::setup_file_name(machine));
			};
			reporter.check(setupFor(::platform::machine_arch::x64) == "imagewalker-3.0-setup.exe" &&
			                   setupFor(::platform::machine_arch::arm64) == "imagewalker-3.0-setup.exe" &&
			                   setupFor(::platform::machine_arch::x86) == "imagewalker-3.0-setup-x86.exe",
			               L"an update fetches the setup for the Windows it runs on: the 32-bit one on 32-bit Windows");

			const auto daily = updates::build_version_request("3.0.0.8", "Windows 11", true, 0x104811ULL);
			const auto findParam = [](const ::platform::web_request& req,
			                          const std::string_view key) -> std::optional<std::string>
			{
				for (const auto& [name, value] : req.query)
					if (name == key) return value;
				return std::nullopt;
			};
			reporter.check(daily.path == "/ver" && findParam(daily, "v") == "3.0.0.8" && findParam(daily, "f") == "1" &&
			                   findParam(daily, "os") == "Windows 11" && findParam(daily, "s") == "104811" &&
			                   !findParam(daily, "ft"),
			               L"daily /ver request carries version, first-run, OS and environment without feature flags");

			const auto manual = updates::build_version_request("3.0.0.8", "Linux");
			reporter.check(manual.path == "/ver" && findParam(manual, "v") == "3.0.0.8" &&
			                   findParam(manual, "os") == "Linux" && !findParam(manual, "f") &&
			                   !findParam(manual, "s") && !findParam(manual, "ft"),
			               L"manual /ver request carries only version and OS");

			const auto offered = updates::parse_version_response(200,
			                                                     R"({"current_version":"3.0.0.9","action":"update"})",
			                                                     "3.0.0.8");
			const auto current = updates::parse_version_response(200,
			                                                     R"({"current_version":"3.0.0.8","action":"none"})",
			                                                     "3.0.0.8");
			const auto failedStatus = updates::parse_version_response(503, R"({"current_version":"3.0.0.9"})",
			                                                          "3.0.0.8");
			const auto failedBody = updates::parse_version_response(200, R"({"current_version":"invalid"})", "3.0.0.8");
			reporter.check(offered.ok && offered.currentVersion == "3.0.0.9" && offered.updateAvailable && current.ok &&
			                   !current.updateAvailable && !failedStatus.ok && !failedBody.ok,
			               L"/ver response parser recognises offers, up-to-date answers and errors");

			MainWindowAccess host;
			reporter.check(host.create(), L"the update test window is created");
			const auto lightbulb = host.window->find_command("new_version");
			reporter.check(lightbulb && lightbulb->command()->icon == icon_index::lightbulb &&
			                   lightbulb->command()->highlight && !lightbulb->command()->visible,
			               L"new_version uses the highlighted lightbulb icon and stays hidden while up to date");

			host.set_update_state(true, "99.0.0.0", 0, false);
			reporter
				.check(host.new_version_available() && lightbulb->command()->visible &&
			               lightbulb->command()->tooltip_text.contains("99.0.0.0"),
			           L"a newer available version shows the lightbulb button with the offered version in its tooltip");

			const int nextWeek = static_cast<int>(::core::utc_now().to_days()) + 7;
			host.set_update_state(true, "99.0.0.0", nextWeek, false);
			reporter.check(!host.new_version_available() && !lightbulb->command()->visible,
			               L"snoozing an update hides the lightbulb until the reminder day");

			host.set_update_state(false, "99.0.0.0", 0, false);
			reporter.check(!host.new_version_available() && !lightbulb->command()->visible,
			               L"disabling update checks in options hides the lightbulb button");

			host.save_settings();
			MainWindowAccess reloaded;
			reloaded.load_settings();
			reporter.check(!reloaded.check_for_updates() && reloaded.available_version() == "99.0.0.0" &&
			                   !reloaded.first_run_ever(),
			               L"update check preference and version state persist across restarts");

			MainWindowAccess headless(nullptr, MainWindowAccess::Frame::headless);
			reporter.check(headless.create(), L"headless window created for modal busy dialog test");
			reporter.check(!updates::run_busy_dialog(headless.window->frame(), icon_index::lightbulb, "Updates",
			                                         "Checking for updates...", [] {}),
			               L"busy dialog returns false cleanly when the frame has no native dialog host");

			// Exercise run_busy_dialog's full modal lifecycle (layout, paint, background web queue, completion and
			// cancellation) against a fake dialog_frame.
			struct FakeBusyDialog final : ::ui::null_frame
			{
				::ui::frame_host& host;
				bool cancelImmediately{};
				bool closed{};
				bool canceled{};
				bool destroyed{};
				::ui::test::fake_measure_context measure;

				FakeBusyDialog(::ui::frame_host& h, const bool cancel) : host(h), cancelImmediately(cancel) {}
				void layout() override { host.on_window_layout(measure, {420, 160}, false); }
				void position(const core::recti b) override { host.on_window_layout(measure, b.extent(), false); }
				void close(const bool isCancel) override
				{
					canceled = isCancel;
					closed = true;
				}
				void destroy() override { destroyed = true; }
				::ui::close_result wait_for_close(std::chrono::milliseconds) override
				{
					::ui::test::fake_draw_context dc;
					host.on_window_paint(dc);
					if (cancelImmediately)
					{
						close(true);
						return ::ui::close_result::cancel;
					}
					const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
					while (!closed && std::chrono::steady_clock::now() < deadline)
						::platform::pump_ui_tasks(std::chrono::milliseconds(5));
					return closed && !canceled ? ::ui::close_result::ok : ::ui::close_result::cancel;
				}
			};
			struct FakeBusyParent final : ::ui::null_frame
			{
				bool cancelNext{};
				bool enabled{true};
				void enable(const bool on) override { enabled = on; }
				::ui::dialog_frame_ptr create_dlg(::ui::frame_host& h) override
				{
					return std::make_unique<FakeBusyDialog>(h, cancelNext);
				}
			};

			FakeBusyParent parent;
			auto ran = std::make_shared<std::atomic_bool>(false);
			const bool completed = updates::run_busy_dialog(parent, icon_index::lightbulb, "Updates",
			                                                "Checking for updates...", [ran] { ran->store(true); });
			reporter.check(completed && ran->load(),
			               L"modal busy dialog runs background work on the web queue and closes cleanly on completion");

			parent.cancelNext = true;
			auto lateGate = std::make_shared<std::atomic_bool>(false);
			const bool cancelled = updates::run_busy_dialog(parent, icon_index::download, "Updates",
			                                                "Please wait while the update is downloaded...",
			                                                [lateGate] { lateGate->store(true); });
			reporter.check(!cancelled, L"cancelling the modal busy dialog returns false cleanly");
		}

		void test_crash_reports(Reporter& reporter)
		{
			reporter.section(L"Crash reports");
			const auto run = ::platform::read_crashed_run(crash_reports::text(true));
			reporter.check(run.release == IW30_VERSION && run.build.empty() && run.reports,
			               L"a report names the release that crashed, and that the run sends reports");
			reporter.check(!::platform::read_crashed_run(crash_reports::text(false)).reports &&
			                   crash_reports::text(true).size() < ::platform::max_crash_report_text,
			               L"or that it sends none, in the room a report has for it");

			const auto to = crash_reports::destination();
			reporter.check(to.host == "diffractor.com" && to.product == "ImageWalker" && to.deflate,
			               L"reports go to diffractor.com as ImageWalker's, compressed");

			// A minidump is mostly zeros and repeats, and zlib reads back what the zip holds as it was.
			const std::string text = "a minidump " + std::string(4096, '\0') + " and repeats";
			const auto deflated = crash_reports::deflate_raw(
				std::span(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
			std::string inflated(text.size(), '\0');
			auto ok = deflated && deflated->size() < text.size();
			if (ok)
			{
				auto input = *deflated;
				z_stream stream{};
				ok = inflateInit2(&stream, -MAX_WBITS) == Z_OK;
				stream.next_in = input.data();
				stream.avail_in = static_cast<uInt>(input.size());
				stream.next_out = reinterpret_cast<Bytef*>(inflated.data());
				stream.avail_out = static_cast<uInt>(inflated.size());
				ok = ok && inflate(&stream, Z_FINISH) == Z_STREAM_END && stream.total_out == text.size();
				inflateEnd(&stream);
			}
			reporter.check(ok && inflated == text, L"a report's files are deflated as zlib inflates them");

			MainWindowAccess host;
			reporter.check(host.send_crash_reports(), L"crash reports are sent unless the user turns them off");
			host.set_send_crash_reports(false);
			host.save_settings();
			MainWindowAccess reloaded;
			reloaded.load_settings();
			reporter.check(!reloaded.send_crash_reports(), L"and that choice persists across restarts");
		}

		void test_breadcrumbs(Reporter& reporter)
		{
			reporter.section(L"Breadcrumbs");
			using system_fixtures::fixture_path;
			std::vector<std::filesystem::path> opened;
			int edits = 0;
			const auto crumbs = std::make_unique<Breadcrumbs>(
				Breadcrumbs::Events{[&opened](const std::filesystem::path& path) { opened.push_back(path); }, [&edits] {
				++edits;
			}, {}});
			const auto folder = fixture_path(L"C:\\test builds\\Flickr");
			const auto parent = fixture_path(L"C:\\test builds");
			const auto centre = [](const core::recti bounds)
			{
				return core::pointi{(bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2};
			};
			crumbs->folder(folder);
			::ui::test::fake_measure_context measure;
			measure.metrics.char_width = 10;
			crumbs->layout(measure, {0, 0, 600, 30});
			const auto shown = crumbs->crumbs();
			reporter.check(shown.size() >= 3 && !crumbs->hidden() && paths::equal(shown.back().path, folder) &&
			                   shown[shown.size() - 2].label == L"test builds",
			               L"a wide address shows a part for each folder from the root down to the one shown");
			if (shown.size() < 3) return;
			crumbs->press(centre(shown[shown.size() - 2].bounds));
			reporter.check(opened.size() == 1 && paths::equal(opened.front(), parent),
			               L"pressing a part opens its folder");
			crumbs->press(centre(shown.back().bounds));
			reporter.check(opened.size() == 1, L"pressing the part for the folder shown opens nothing again");
			crumbs->press({590, 15});
			reporter.check(edits == 1, L"a press beside the parts asks for a path to be typed");
			crumbs->layout(measure, {0, 0, 170, 30});
			reporter.check(crumbs->hidden() > 0 && !crumbs->overflow().is_empty() && !crumbs->crumbs().empty() &&
			                   paths::equal(crumbs->crumbs().back().path, folder) &&
			                   crumbs->crumbs().back().chevron.right <= 170,
			               L"a narrow address hides the folders nearest the root first, behind a menu of them");
		}

		void test_fullscreen_strip(Reporter& reporter)
		{
			reporter.section(L"Full screen thumbnail selector from details");
			MainWindowAccess host;
			reporter.check(host.create(), L"the canvas host is created");
			// Wide enough for every column's heading whole.
			host.resize({0, 0, 1800, 900});
			auto& canvas = host.image_canvas();
			canvas.set_detail_kinds(1u << static_cast<unsigned>(files::ItemKind::image));
			std::vector<files::FolderItem> photos(14);
			for (size_t i = 0; i < photos.size(); ++i)
			{
				photos[i].path = L"unopened-marker-" + std::to_wstring(i) + L".jpg";
				photos[i].kind = files::ItemKind::image;
			}
			canvas.set_items(photos, photos.size());
			const auto paint = [&canvas]
			{
				auto draw = std::make_unique<RecordingDraw>();
				canvas.on_window_paint(*draw);
				return draw;
			};
			const auto browsing = paint();
			reporter.check(browsing->find_text(L"Date modified") != nullptr,
			               L"a group listed as details draws its column headings while browsing");
			canvas.set_fullscreen(true);
			const auto fullscreen = paint();
			reporter.check(fullscreen->find_text(L"Filmstrip") && !fullscreen->find_text(L"Date modified"),
			               L"full screen draws its thumbnail strip without the details' headings");
			if (const auto* strip = fullscreen->find_text(L"Filmstrip"))
			{
				const int width = ui::client_rect(host.canvas_pane().frame()).width;
				canvas.on_pointer_down({.loc = {width - 155, strip->y + 8}});
				canvas.on_pointer_move({.loc = {width - 63, strip->y + 8}, .captured = true});
				canvas.on_pointer_up({.loc = {width - 63, strip->y + 8}});
				reporter.check(canvas.thumbnail_size() > 200 && canvas.thumbnail_selector_visible(),
				               L"dragging the fullscreen size slider enlarges thumbnails without collapsing the strip");
			}
			canvas.set_items(photos, photos.size());
			const auto markers = [&]
			{
				const auto frame = paint();
				std::vector<int> positions;
				const auto tick = theme::to_color(theme::color_of(theme::Role::highlight));
				for (const auto& fill : frame->fills)
					if (fill.rect.width() == 2 && fill.rect.height() == 18 && fill.color == tick)
						positions.push_back(fill.rect.left);
				return positions;
			};
			canvas.select_index(0, false, false);
			const auto first = markers();
			canvas.select_index(10, false, false);
			const auto later = markers();
			reporter.check(first.size() == 1 && later.size() == 1 && later.front() > first.front(),
			               L"the blue filmstrip tick follows the selected photo through total strip content");
			canvas.set_fullscreen(false);
			reporter.check(paint()->find_text(L"Date modified") != nullptr,
			               L"leaving full screen brings the details' headings back");
		}

		// The panel's text has the keyboard only while it is shown and pressed last: a right-click off it, full screen's
		// panel without a description and another folder opened each give Copy, Select all and Escape back to the items.
		void test_panel_text_keyboard(Reporter& reporter)
		{
			reporter.section(L"The panel's text has the keyboard only while it is shown");
			MainWindowAccess host;
			reporter.check(host.create(), L"the canvas host is created");
			host.resize({0, 0, 1800, 900});
			auto& canvas = host.image_canvas();
			files::FolderItem photo;
			photo.path = L"unopened-text-a.jpg";
			photo.kind = files::ItemKind::image;
			photo.width = 3000;
			photo.height = 2000;
			auto other = photo;
			other.path = L"unopened-text-b.jpg";
			canvas.set_items({photo, other}, 2);
			canvas.select_index(0, false, false);
			files::Metadata md;
			md.description = L"Trailer https://example.com/heat now";
			ImageCanvasAccess::show_metadata(canvas, photo.path, md);
			const auto paint = [&canvas]
			{
				auto draw = std::make_unique<RecordingDraw>();
				canvas.on_window_paint(*draw);
				return draw;
			};
			paint();

			const auto text = ImageCanvasAccess::panel_text(canvas);
			reporter.check(static_cast<bool>(text), L"the photo's description is text to select");
			if (!text) return;
			text.text->select(0, 7);
			reporter.check(canvas.text_selected(), L"text selected in the panel has the keyboard");

			const auto onText = text.text->bounds.offset(text.offset).top_left() + core::pointi{2, 4};
			canvas.on_pointer_down({.loc = onText, .button = ::platform::pointer_button::right});
			canvas.on_pointer_up({.loc = onText, .button = ::platform::pointer_button::right});
			reporter.check(canvas.text_selected(), L"a right-click on the text keeps it the keyboard, for its menu");
			const auto tile = ImageCanvasAccess::item_rect(canvas, 0);
			const core::pointi onTile{tile.x + tile.width / 2, tile.y + tile.height / 2};
			canvas.on_pointer_down({.loc = onTile, .button = ::platform::pointer_button::right});
			canvas.on_pointer_up({.loc = onTile, .button = ::platform::pointer_button::right});
			reporter.check(!canvas.text_has_keyboard(), L"a right-click off the text gives the keyboard to the items");

			text.text->select(0, 7);
			canvas.set_fullscreen(true);
			ImageCanvasAccess::compose_panel(canvas);
			reporter.check(!canvas.text_has_keyboard(),
			               L"full screen, whose panel shows no description, gives the keyboard to the items");
			canvas.set_fullscreen(false);

			ImageCanvasAccess::compose_panel(canvas);
			if (const auto shown = ImageCanvasAccess::panel_text(canvas)) shown.text->select(0, 7);
			canvas.clear_selection();
			canvas.clear_preview();
			canvas.set_items({other}, 1);
			ImageCanvasAccess::compose_panel(canvas);
			reporter.check(!canvas.text_has_keyboard() && !canvas.select_all_text(),
			               L"another folder opened leaves Select all to its items, not to the text no longer shown");
		}

		void test_items_groups(Reporter& reporter)
		{
			reporter.section(L"Items in groups by type");
			MainWindowAccess host;
			reporter.check(host.create(), L"the canvas host is created");
			host.resize({0, 0, 1800, 900});
			auto& canvas = host.image_canvas();
			std::vector<files::FolderItem> items;
			const auto add = [&items](const std::wstring& name, const files::ItemKind kind, const int width = 0,
			                          const int height = 0)
			{
				files::FolderItem item;
				item.path = L"unopened-group-" + name;
				item.kind = kind;
				item.width = width;
				item.height = height;
				items.push_back(std::move(item));
			};
			add(L"a", files::ItemKind::folder);
			add(L"b", files::ItemKind::folder);
			for (int i = 0; i < 9; ++i) add(std::to_wstring(i) + L".jpg", files::ItemKind::image, 3000, 2000);
			add(L"c.mp4", files::ItemKind::video, 1920, 1080);
			add(L"d.mp3", files::ItemKind::audio);
			const auto count = items.size();
			canvas.set_items(std::move(items), count);
			const auto paint = [&canvas]
			{
				auto draw = std::make_unique<RecordingDraw>();
				canvas.on_window_paint(*draw);
				return draw;
			};
			const auto listed = paint();
			const auto& groups = canvas.groups();
			reporter.check(groups.size() == 4 && groups[0].kind == files::ItemKind::folder && groups[0].last == 2 &&
			                   groups[1].kind == files::ItemKind::image && groups[1].first == 2 &&
			                   groups[1].last == 11 && groups[2].kind == files::ItemKind::video &&
			                   groups[3].kind == files::ItemKind::audio,
			               L"the items are listed in a group for each type, in order");
			reporter.check(listed->find_text(L"folders") && listed->find_text(L"photos") &&
			                   listed->find_text(L"videos") && listed->find_text(L"audio"),
			               L"each group is headed by what it holds");
			const auto photo = ImageCanvasAccess::item_rect(canvas, 2);
			const auto next = ImageCanvasAccess::item_rect(canvas, 3);
			const auto folder = ImageCanvasAccess::item_rect(canvas, 0);
			reporter.check(photo.width > photo.height && next.y == photo.y && next.x > photo.right(),
			               L"a photo's thumbnail takes the photo's shape, beside the next in its row");
			reporter.check(std::abs(folder.width - folder.height) <= folder.height / 4,
			               L"a folder's tile is about square");
			if (groups.size() < 2) return;
			const auto toggle = groups[1].toggle;
			const auto headerY = groups[1].header.y;
			canvas.on_pointer_down({.loc = {toggle.x + toggle.width / 2, toggle.y + toggle.height / 2}});
			canvas.on_pointer_up({.loc = {toggle.x + toggle.width / 2, toggle.y + toggle.height / 2}});
			const auto details = paint();
			const auto row = ImageCanvasAccess::item_rect(canvas, 2);
			reporter.check(canvas.detail_kinds() == 1u << static_cast<unsigned>(files::ItemKind::image) &&
			                   canvas.groups().size() == 4 && canvas.groups()[1].details &&
			                   !canvas.groups()[0].details && canvas.groups()[1].header.y == headerY,
			               L"a group's own button turns that group alone to details, its heading staying put");
			reporter.check(details->find_text(L"Date modified") != nullptr &&
			                   row.width == canvas.groups()[1].header.width,
			               L"a group of details has column headings and a row for each item across the list");
			canvas.on_pointer_down({.loc = {toggle.x + toggle.width / 2, toggle.y + toggle.height / 2}});
			canvas.on_pointer_up({.loc = {toggle.x + toggle.width / 2, toggle.y + toggle.height / 2}});
			paint();
			reporter.check(canvas.detail_kinds() == 0 && !canvas.groups()[1].details,
			               L"and pressed again turns it back to thumbnails");
		}

		void test_items_scrollbar_map(Reporter& reporter)
		{
			reporter.section(L"Items scroll bar minimap");
			MainWindowAccess host;
			reporter.check(host.create(), L"the canvas host is created");
			host.resize({0, 0, 1180, 490});
			auto& canvas = host.image_canvas();
			std::vector<files::FolderItem> items(45);
			for (size_t i = 0; i < items.size(); ++i)
			{
				const auto video = i >= 24;
				items[i].path = L"unopened-scroll-map-" + std::to_wstring(i) + (video ? L".mp4" : L".jpg");
				items[i].kind = video ? files::ItemKind::video : files::ItemKind::image;
				items[i].width = video ? 1920 : 3000;
				items[i].height = video ? 1080 : 2000;
			}
			const auto count = items.size();
			canvas.set_items(std::move(items), count);
			canvas.select_index(0, false, false);
			const auto paint = [&]
			{
				auto draw = std::make_unique<RecordingDraw>();
				canvas.on_window_paint(*draw);
				return draw;
			};
			const auto first = paint();
			const auto headerY = canvas.groups().empty() ? 0 : canvas.groups().front().header.y;
			const auto width = host.canvas_pane().frame().client_extent().cx;
			const auto find_map = [width](const RecordingDraw& draw)
			{
				return std::ranges::find_if(draw.textures, [width](const auto& entry) {
					return entry.bounds.right == width && entry.bounds.width() >= 24 && entry.texture &&
					       entry.texture->surface;
				});
			};
			const auto map = find_map(*first);
			reporter.check(map != first->textures.end(), L"the list's scroll bar is a map of it, at the canvas's edge");
			if (map == first->textures.end()) return;
			const auto& scroller = ImageCanvasAccess::items_scroller(canvas);
			const auto list = scroller.scroll_extent();
			reporter.check(map->bounds.height() == core::mul_div(list.cy, map->bounds.width(), list.cx) &&
			                   map->bounds.bottom < scroller.scroll_bounds().bottom - 2,
			               L"the map is the list at one scale, ending short of the bar's foot when the list is short");
			const auto colours = [](const core::surface& surface)
			{
				std::map<core::color32, size_t> found;
				for (int y = 0; y < surface.dimensions().cy; ++y)
				{
					const auto* row = reinterpret_cast<const core::color32*>(surface.pixels() + y * surface.stride());
					for (int x = 0; x < surface.dimensions().cx; ++x)
						if (row[x] != 0) ++found[row[x]];
				}
				return found;
			};
			const auto ink = ::ui::scroll_map::entry_ink(theme::packed(theme::color_of(theme::Role::window)),
			                                             theme::packed(theme::color_of(theme::Role::windowText)));
			const auto before = colours(*map->texture->surface);
			reporter.check(before.size() == 1 && before.contains(ink) && before.at(ink) > count * 2,
			               L"each item covers a rectangle of the map, in one grey");
			const auto rail = map->bounds;
			// The videos start where the photos' band ends: a line across the map there, a faint dark band just below
			// it, and the videos' symbol centred on that.
			const auto boundary = scroller.sections().size() == 2
			                          ? rail.top + scroller.logical_to_scrollbar_pos(scroller.sections().front().y)
			                          : -1;
			const auto across = [&rail](const core::recti bounds)
			{
				return bounds.left == rail.left && bounds.right == rail.right;
			};
			const auto divider = std::ranges::find_if(first->fills, [&](const auto& fill)
			{ return across(fill.rect) && fill.rect.height() <= 2 && fill.rect.top == boundary; });
			const auto heading = std::ranges::find_if(first->fills, [&](const auto& fill)
			{
				return across(fill.rect) && fill.rect.top == boundary + 1 && fill.rect.height() == first->icon_cxy &&
				       fill.color.r == 0.0f && fill.color.a < 0.4f;
			});
			const auto video = ::ui::icon_to_utf8(icon_index::video);
			const auto label = heading == first->fills.end() ? first->texts.end()
			                                                 : std::ranges::find_if(first->texts, [&](const auto& text)
			{ return text.clip == heading->rect && text.text == video; });
			reporter.check(divider != first->fills.end() && label != first->texts.end(),
			               L"a line across the map divides photos from videos, their symbol on a faint band below it");
			ImageCanvasAccess::deliver_thumbnail(canvas, 1, 30, 20, 0xFFFF0000u);
			const auto shown = paint();
			const auto shownMap = find_map(*shown);
			reporter
				.check(shownMap != shown->textures.end() && colours(*shownMap->texture->surface) == before,
			           L"a thumbnail made leaves the map as it was: it shows where the items lie, not what they show");
			if (shownMap == shown->textures.end()) return;
			const auto focus_line = [](const RecordingDraw& draw, const core::recti bounds)
			{
				const auto tick = theme::to_color(theme::color_of(theme::Role::highlight));
				const auto found = std::ranges::find_if(draw.fills, [&](const auto& fill)
				{ return fill.rect.left == bounds.left && fill.rect.right == bounds.right && fill.color == tick; });
				return found != draw.fills.end() ? found->rect.top : -1;
			};
			const auto initialFocus = focus_line(*shown, shownMap->bounds);
			const auto uploads = shownMap->texture->updates;
			canvas.select_index(static_cast<int>(count) - 1, false, false);
			const auto later = paint();
			reporter.check(initialFocus >= 0 && focus_line(*later, shownMap->bounds) > initialFocus &&
			                   shownMap->texture->updates == uploads,
			               L"the blue line follows the selection without painting the map again");
			reporter.check(canvas.groups().empty() || canvas.groups().front().header.y < headerY,
			               L"selecting the last item scrolls it into view");
			const core::pointi top{shownMap->bounds.left + 4, shownMap->bounds.top + 1};
			canvas.on_pointer_down({.loc = top});
			canvas.on_pointer_up({.loc = top});
			paint();
			reporter.check(!canvas.groups().empty() && canvas.groups().front().header.y == headerY &&
			                   canvas.focused_index() == static_cast<int>(count) - 1,
			               L"pressing the top of the scroll bar scrolls back to the top without moving the focus");
			// The bar takes the theme as it is now, not as it was when the window was made.
			const auto choice = theme::choice();
			theme::apply(theme::Appearance::light);
			const auto lit = paint();
			theme::apply(choice);
			const auto text = theme::packed(theme::color_of(theme::Look::light, theme::Role::windowText));
			const auto litMap = find_map(*lit);
			const auto window = litMap == lit->textures.end() ? lit->fills.end()
			                                                  : std::ranges::find_if(lit->fills, [&](const auto& fill)
			{
				return fill.rect.left == litMap->bounds.left && fill.rect.right == litMap->bounds.right &&
				       fill.rect.height() > 2 && fill.color.a < 0.3f && fill.color == core::color(text, fill.color.a);
			});
			reporter.check(window != lit->fills.end(),
			               L"the window over the part on screen takes the theme chosen since the window was made");

			// Dragging the media/items splitter across the selection stack keeps drag focus, Escape restores it,
			// and capture loss ends it cleanly without leaving a stuck drag.
			const auto splitRect = ImageCanvasAccess::splitter_bounds(canvas);
			const int startPos = canvas.splitter_position();
			const core::pointi grab{splitRect.x + splitRect.width / 2, splitRect.y + 20};
			const auto stackRect = ImageCanvasAccess::selection_stack_bounds(canvas);
			const core::pointi overStack{!stackRect.is_empty() ? stackRect.x + stackRect.width / 2 : grab.x - 160,
			                             !stackRect.is_empty() ? stackRect.y + stackRect.height / 2 : 300};
			canvas.on_pointer_down({.loc = grab});
			canvas.on_pointer_move({.loc = overStack, .captured = true});
			const int draggedPos = canvas.splitter_position();
			canvas.on_pointer_up({.loc = overStack});
			reporter.check(draggedPos < startPos - 40,
			               L"dragging the canvas splitter across the selection stack does not lose drag focus");
			// Moving without a button held after release must not keep dragging the splitter.
			canvas.on_pointer_move({.loc = grab, .captured = false});
			reporter.check(canvas.splitter_position() == draggedPos, L"releasing the splitter ends the drag cleanly");
			// Capture loss mid-drag restores the position and releases tracking.
			const auto splitAfter = ImageCanvasAccess::splitter_bounds(canvas);
			const core::pointi grab2{splitAfter.x + splitAfter.width / 2, splitAfter.y + 20};
			canvas.on_pointer_down({.loc = grab2});
			canvas.on_pointer_move({.loc = {grab2.x + 120, grab2.y}, .captured = true});
			reporter.check(canvas.splitter_position() > draggedPos + 40,
			               L"a second splitter drag moves smoothly rightward");
			canvas.on_event(::ui::capture_lost_event{});
			reporter.check(canvas.splitter_position() == draggedPos,
			               L"capture loss mid-drag cancels cleanly and restores the starting splitter position");
		}

		void test_browse_playback(Reporter& reporter)
		{
			using media_fixtures::wait_until;
			reporter.section(L"Playback in Browse");
			const auto root = system_fixtures::fixture_folder(L"iw30-browse-playback");
			std::error_code error;
			if (root.empty() || !std::filesystem::create_directory(root, error))
			{
				reporter.check(false, L"the inline video fixture has a writable folder");
				return;
			}
			const auto video = root / L"numbered.avi";
			const ::core::scope_exit cleanup([&]
			{
				std::filesystem::remove(video, error);
				std::filesystem::remove(root, error);
			});
			const bool ready = media_fixtures::save(video, media_fixtures::avi(media_fixtures::numbered_pixel));
			reporter.check(ready, L"an inline video fixture is available");
			if (!ready) return;
			MainWindowAccess host;
			if (!host.create())
			{
				reporter.check(false, L"the browse surface is available");
				return;
			}
			auto& canvas = host.image_canvas();
			const auto other = root / L"other";
			const auto press = [&host](const ::platform::key key)
			{
				host.window->key(key, {});
			};
			const auto player = [&]
			{
				return ImageCanvasAccess::player(canvas);
			};
			canvas.set_items({{video, files::ItemKind::video}, {other, files::ItemKind::folder}}, 2);
			std::vector<::core::const_surface_ptr> presented;
			auto presentedStill = true;
			canvas.set_presentation_handler(
				[&presented, &presentedStill](::core::const_surface_ptr picture, const bool still)
			{
				presented.push_back(std::move(picture));
				presentedStill = still;
			});
			canvas.select_index(0, false, false);
			const bool opened = wait_until([&] { return player() && player()->picture(); }, std::chrono::seconds(3));
			reporter.check(opened && player()->status().state != media::PlaybackState::playing && canvas.transport() &&
			                   canvas.transport()->is_visible(),
			               L"selecting a clip opens it in the player, paused on its first picture, its controls "
			               L"under it");
			if (!opened) return;
			reporter.check(!presented.empty() && presented.back() == player()->picture() && !presentedStill,
			               L"another screen showing the selection is told the clip's picture as the player shows it, "
			               L"which it does not zoom");
			RecordingDraw drawn;
			canvas.on_window_paint(drawn);
			const auto& transport = canvas.transport();
			reporter.check(drawn.find_text(L"0:00") && drawn.find_text(L"0:01") &&
			                   transport->play_command()->icon == icon_index::play &&
			                   ::ui::accelerator_text(*transport->play_command()) == "Space",
			               L"the controls show a play button, the time played and the clip's length");
			press(::platform::key::space);
			const bool playing = wait_until([&] { return player()->status().state == media::PlaybackState::playing; },
			                                std::chrono::seconds(3));
			reporter.check(playing && !host.task() && canvas.focused_index() == 0 && canvas.media_playing(),
			               L"Space plays it in the canvas without moving the selection");
			if (!playing) return;
			press(::platform::key::space);
			reporter.check(wait_until([&] { return player()->status().state == media::PlaybackState::paused; },
			                          std::chrono::seconds(2)) &&
			                   transport->play_command()->icon == icon_index::play,
			               L"Space pauses it, and the button shows play again");
			press(::platform::key::f7);
			reporter.check(player()->status().muted && canvas.muted() && transport->state().muted,
			               L"F7 mutes the player and its controls say so");
			press(::platform::key::f7);
			transport->scrubber()->layout(drawn, {0, 0, 400, 24});
			const auto track = transport->scrubber()->parts().track;
			transport->scrubber()->send_event(::ui::pointer_down_event{{.loc = {track.left + track.width() / 2, 12}}});
			reporter.check(transport->scrubber()->dragging() && player()->status().scrubbing,
			               L"pressing the scrubber scrubs to where it was pressed");
			transport->scrubber()->send_event(
				::ui::pointer_up_event{{.loc = {track.left + track.width() * 3 / 4, 12}}});
			reporter.check(!transport->scrubber()->dragging() && wait_until(
																	 [&]
			{
				return !player()->status().scrubbing &&
				       std::abs(player()->status().position - media::ticksPerSecond * 3 / 4) <
				           media::ticksPerSecond / 20;
			}, std::chrono::seconds(2)),
			               L"letting go seeks exactly where the scrub ended");
			press(::platform::key::comma);
			reporter
				.check(player()->status().position == 0 && player()->status().state != media::PlaybackState::playing,
			           L", jumps back five seconds, here to the start, leaving the clip paused, as Diffractor's does");
			press(::platform::key::period);
			reporter.check(player()->status().position >= media::ticksPerSecond / 2, L"and . jumps on through it");
			canvas.key_down(::platform::key::right, {});
			reporter.check(!player() && paths::equal(canvas.path(), other) && canvas.focused_index() == 1 &&
			                   !transport->is_visible(),
			               L"moving to another item stops and releases playback without closing Browse");
			const auto jump = host.window->find_command("playback_seek_forward");
			if (jump) jump->refresh();
			reporter.check(jump && !jump->enabled(), L"with nothing to play, . has nothing to jump through");
			RecordingDraw folderDrawn;
			canvas.on_window_paint(folderDrawn);
			reporter.check(!presented.empty() && !presented.back(),
			               L"and another screen is told there is no picture to show for a folder");
			canvas.set_presentation_handler({});
		}

		// Diffractor's playback options in Browse, from the status bar's Playback Options: the volumes, Autoplay -
		// which Play and pause set - what follows a clip that ends, and the subtitle files beside a video.
		void test_playback_options(Reporter& reporter)
		{
			using media_fixtures::wait_until;
			using namespace std::chrono_literals;
			reporter.section(L"Playback options in Browse");
			const auto root = system_fixtures::fixture_folder(L"iw30-playback-options");
			std::error_code error;
			if (root.empty() || !std::filesystem::create_directory(root, error))
			{
				reporter.check(false, L"the playback fixtures have a writable folder");
				return;
			}
			const ::core::scope_exit cleanup([&] { std::filesystem::remove_all(root, error); });
			const auto first = root / L"one.avi";
			const auto second = root / L"two.avi";
			const auto text = [](const std::string_view value)
			{
				return media_fixtures::Bytes(value.begin(), value.end());
			};
			const auto clip = media_fixtures::avi(media_fixtures::numbered_pixel);
			const bool ready =
				media_fixtures::save(first, clip) && media_fixtures::save(second, clip) &&
				media_fixtures::save(root / L"one.srt",
			                         text("1\r\n00:00:00,000 --> 00:00:01,000\r\nHello from <i>a file</i>\r\n")) &&
				media_fixtures::save(root / L"two.en.forced.srt",
			                         text("1\n00:00:00,000 --> 00:00:01,000\nA sign in English\n"));
			reporter.check(ready, L"two clips and their subtitle files are written");
			if (!ready) return;
			MainWindowAccess host;
			if (!host.create())
			{
				reporter.check(false, L"the browse surface is available");
				return;
			}
			auto& canvas = host.image_canvas();
			const auto player = [&canvas]
			{
				return ImageCanvasAccess::player(canvas);
			};
			const auto state = [&player]
			{
				return player() ? player()->status().state : media::PlaybackState::closed;
			};
			const auto position = [&player]
			{
				return player() ? player()->status().position : std::int64_t{-1};
			};
			const auto run = [&host](const std::string_view id)
			{
				if (const auto command = host.window->find_command(id)) ::ui::run_command(command->command());
			};
			const auto checked = [&host](const std::string_view id)
			{
				const auto command = host.window->find_command(id);
				if (!command) return false;
				command->refresh();
				return command->command()->checked;
			};
			const auto press = [&host](const ::platform::key key)
			{
				host.window->key(key, {});
			};
			// The canvas's tick, the window's timer, follows what plays.
			const auto ticked = [&canvas](const std::function<bool()>& done, const std::chrono::milliseconds timeout)
			{
				return wait_until([&]
				{
					canvas.tick();
					return done();
				}, timeout);
			};
			const auto shows = [&canvas](const std::wstring_view line)
			{
				canvas.tick();
				RecordingDraw drawn;
				canvas.on_window_paint(drawn);
				return drawn.find_text(line) != nullptr;
			};

			std::vector<std::string> lead;
			for (auto* const control : host.window->bar_controls())
				if (control->traits.kind == ::ui::control_kind::toolbar)
				{
					const auto* const bar = static_cast<const ::ui::toolbar*>(control);
					std::vector<std::string> ids;
					for (const auto& button : bar->buttons()) ids.push_back(command_id(button.command));
					if (std::ranges::find(ids, "options") != ids.end()) lead = std::move(ids);
				}
			const auto options = std::ranges::find(lead, "options");
			std::vector<std::string> rows;
			if (const auto menu = host.window->find_command("playback_menu"); menu && menu->command()->menu)
				for (const auto& row : menu->command()->menu())
					if (!row || !row->content) rows.push_back(row ? row->text : "|");
			const std::vector<std::string> diffractor{"Volume 200%",
			                                          "Volume 100%",
			                                          "Volume 75%",
			                                          "Volume 50%",
			                                          "Volume 25%",
			                                          "Mute",
			                                          "|",
			                                          "Autoplay selected media",
			                                          "Continue with the next item",
			                                          "Resume playing media from last position",
			                                          "|",
			                                          "Repeat play all media items",
			                                          "Repeat play one item",
			                                          "Don't repeat"};
			reporter.check(options != lead.end() && options + 1 != lead.end() && options[1] == "playback_menu" &&
			                   rows.size() >= diffractor.size() &&
			                   std::equal(diffractor.begin(), diffractor.end(), rows.begin()),
			               L"Playback Options, after Options on the status bar, drops down Diffractor's rows: the "
			               L"volumes, Autoplay, Continue with the next item, Resume and Repeat");

			canvas.set_items({{first, files::ItemKind::video}, {second, files::ItemKind::video}}, 2);
			canvas.select_index(0, false, false);
			const bool opened = ticked([&]
			{ return player() && player()->picture() && !player()->status().streams.empty(); }, 3s);
			reporter.check(opened && state() != media::PlaybackState::playing && !checked("playback_auto_play"),
			               L"with Autoplay off, as it starts, a clip selected opens paused");
			if (!opened) return;
			const auto& transport = canvas.transport();
			run("playback_volume50");
			reporter.check(canvas.playback().volume == 50 && player()->status().volume == 0.5f &&
			                   transport->state().volume == 0.5 && checked("playback_volume50") &&
			                   !checked("playback_volume100"),
			               L"Volume 50% sets the player's volume, which the slider shows and the menu checks");
			run("playback_volume200");
			reporter.check(player()->status().volume == media::loudestVolume && transport->state().volume == 1.0 &&
			                   checked("playback_volume200"),
			               L"Volume 200% plays louder than full volume, the slider at its end");
			run("playback_volume0");
			reporter.check(player()->status().muted && transport->state().muted && checked("playback_volume0") &&
			                   !checked("playback_volume200"),
			               L"Mute mutes the player, and its controls say so");
			run("playback_volume100");
			reporter.check(!player()->status().muted && player()->status().volume == 1.0f &&
			                   checked("playback_volume100"),
			               L"choosing a volume sounds again");

			const auto streams = transport->streams_menu();
			const auto file = std::ranges::find_if(streams, [](const ::ui::command_ptr& row)
			{ return row && row->text == "one.srt"; });
			const bool offered = file != streams.end() && !(*file)->checked && !shows(L"Hello from a file");
			reporter.check(offered,
			               L"a subtitle file beside the clip naming no language is offered in the controls' streams "
			               L"menu, not shown by itself");
			if (offered) (*file)->invoke();
			reporter.check(offered && ticked([&] { return shows(L"Hello from a file"); }, 3s),
			               L"chosen there, its line shows over the picture, its markup taken out");
			canvas.select_index(1, false, false);
			reporter.check(ticked(
							   [&]
			{
				return player() && paths::equal(player()->path(), second) && state() == media::PlaybackState::ready &&
				       shows(L"A sign in English");
			}, 3s),
			               L"a forced English subtitle file shows by itself, as Diffractor shows one");

			press(::platform::key::space);
			reporter.check(ticked([&] { return state() == media::PlaybackState::playing; }, 2s) &&
			                   checked("playback_auto_play"),
			               L"playing is remembered as Autoplay, as Diffractor remembers it");
			reporter.check(ticked([&]
			{ return state() == media::PlaybackState::paused && position() == 0 && canvas.focused_index() == 1; }, 4s),
			               L"a clip that ends with nothing to follow it rests at its start, paused");
			press(::platform::key::space);
			const bool replaying = ticked([&] { return state() == media::PlaybackState::playing; }, 2s);
			press(::platform::key::space);
			reporter.check(replaying && ticked([&] { return state() == media::PlaybackState::paused; }, 2s) &&
			                   !checked("playback_auto_play"),
			               L"and pausing turns Autoplay off");

			run("playback_auto_play");
			canvas.select_index(0, false, false);
			reporter.check(ticked([&]
			{ return paths::equal(canvas.path(), first) && state() == media::PlaybackState::playing; }, 3s),
			               L"with Autoplay on, a clip selected plays at once");
			run("playback_auto_advance");
			reporter.check(ticked(
							   [&]
			{
				return canvas.focused_index() == 1 && paths::equal(canvas.path(), second) &&
				       state() == media::PlaybackState::playing;
			}, 4s),
			               L"with Continue with the next item, the next clip plays when one ends");
			reporter.check(ticked([&]
			{ return state() == media::PlaybackState::paused && position() == 0 && canvas.focused_index() == 1; }, 4s),
			               L"after the last, without Repeat, the clips stop");
			run("playback_repeat_all");
			press(::platform::key::space);
			reporter.check(ticked(
							   [&]
			{
				return canvas.focused_index() == 0 && paths::equal(canvas.path(), first) &&
				       state() == media::PlaybackState::playing;
			}, 4s),
			               L"Repeat all goes round to the first clip after the last");
			run("playback_repeat_one");
			bool reachedEnd = false;
			reporter.check(ticked(
							   [&]
			{
				reachedEnd = reachedEnd || position() >= media::ticksPerSecond * 9 / 10;
				return reachedEnd && state() == media::PlaybackState::playing &&
				       position() < media::ticksPerSecond / 2 && canvas.focused_index() == 0;
			}, 4s),
			               L"Repeat one plays the same clip again");
			run("playback_repeat_none");
			canvas.stop_media();

			// Two clips compared start together at 0:00, as Diffractor's do, wherever they were scrubbed to before.
			files::FolderItem one{first, files::ItemKind::video};
			one.duration = media::ticksPerSecond;
			one.hasDuration = true;
			auto two = one;
			two.path = second;
			canvas.set_items({one, two}, 2);
			// The numbered clips' frames are blue by their number, sixteen a frame.
			const auto showing = [&](const std::uint32_t frame)
			{
				return ticked([&]
				{
					const auto blues = ImageCanvasAccess::compared_blues(canvas);
					return (blues[0] + 8) / 16 == frame && (blues[1] + 8) / 16 == frame;
				}, 3s);
			};
			const auto compare = [&canvas]
			{
				canvas.select_index(0, false, false);
				canvas.select_index(1, false, true);
			};
			compare();
			reporter.check(canvas.display_form() == display::Form::comparison &&
			                   ImageCanvasAccess::compare_video_position(canvas) == 0 && showing(0),
			               L"two clips compared show their first frames, the scrubber under them at its start");
			ImageCanvasAccess::scrub_compared_videos(canvas, 0.6);
			const bool scrubbed = showing(6);
			compare();
			reporter.check(scrubbed && ImageCanvasAccess::compare_video_position(canvas) == 0 && showing(0),
			               L"compared again after a scrub, both start again from their first frames");
			ImageCanvasAccess::scrub_compared_videos(canvas, 0.6);
			const bool scrubbedAgain = showing(6);
			canvas.toggle_pin(second);
			canvas.select_index(0, false, false);
			reporter.check(scrubbedAgain && canvas.display_form() == display::Form::comparison &&
			                   ImageCanvasAccess::compare_video_position(canvas) == 0 && showing(0),
			               L"and so do two others compared, here the clip pinned and the one selected");
			canvas.clear_pin();
			canvas.select_index(0, false, false);
			canvas.stop_media();

			host.window->save_settings();
			MainWindowAccess restarted;
			restarted.load_settings();
			reporter.check(restarted.image_canvas().playback() == canvas.playback() && canvas.playback().autoAdvance,
			               L"the playback options are saved with the window's settings, and read back");
		}

		void test_edit_panel(Reporter& reporter)
		{
			reporter.section(L"Photo editor controls");
			const auto taskPane = make_task<TaskEdit>();
			auto& task = taskPane->host();
			files::DecodedImage pixels;
			pixels.width = pixels.originalWidth = 160;
			pixels.height = pixels.originalHeight = 120;
			pixels.pixels.assign(160 * 120, 0xff904062);
			EditAccess::prepare(task, L"edit-controls.png", pixels);
			task.attach({});
			place_pane(*taskPane, {0, 0, 1000, 700});
			RecordingDraw draw;
			task.on_window_paint(draw);
			auto& panel = EditAccess::panel(task);
			const auto value = std::ranges::find(panel.controls(), L"Darks", &ui::Control::label);
			const auto chart = std::ranges::find(panel.controls(), ui::ControlKind::custom, &ui::Control::kind);
			if (value == panel.controls().end() || chart == panel.controls().end())
			{
				reporter.check(false, L"tools show an editable tone value and a histogram");
				task.dispose();
				return;
			}
			reporter.check(value->hit.y == value->bounds.y && value->hit.right() < value->valueHit.x,
			               L"wide tools lay the adjustment label, slider and numeric value on one line");
			const auto nearDarks = app::pointi{chart->bounds.x + chart->bounds.width / 4, chart->bounds.y + 10};
			panel.mouse_down(nearDarks);
			reporter.check(EditAccess::darks(task) > 0 && value->value == EditAccess::darks(task),
			               L"dragging a histogram handle updates the matching adjustment and draft together");
			panel.cancel_drag();
			reporter.check(EditAccess::darks(task) == 0 && value->value == 0,
			               L"cancelling the histogram gesture restores both the tone and its control");
			const auto handle = EditAccess::comparison_handle(task).center();
			task.on_pointer_down({.loc = handle});
			reporter.check(EditAccess::is_comparing(task), L"holding the on-photo compare handle shows the split");
			task.on_pointer_up({.loc = handle});
			reporter.check(!EditAccess::is_comparing(task), L"releasing the handle restores the crop workspace");
			place_pane(*taskPane, {0, 0, 370, 640});
			task.on_window_paint(draw);
			reporter.check(value->hit.y > value->bounds.y && value->value == 0,
			               L"narrow tools stack the slider without changing its value");
			task.dispose();
		}

		// The task panels as Diffractor lays its out: the card they open with, the collision choice as radio
		// buttons that drive the plan, and Edit's tools and filmstrip.
		void test_task_panels(Reporter& reporter)
		{
			reporter.section(L"Task panels as Diffractor's");
			std::vector<core::move_only_function<void()>> background, uiQueue;
			::platform::executor executor;
			executor.background = [&background](core::move_only_function<void()> work)
			{
				background.push_back(std::move(work));
				return true;
			};
			executor.foreground = [&uiQueue](core::move_only_function<void()> work)
			{
				uiQueue.push_back(std::move(work));
				return true;
			};
			const auto drain = [&background, &uiQueue]
			{
				while (!background.empty() || !uiQueue.empty())
					for (auto* queue : {&background, &uiQueue})
						while (!queue->empty())
						{
							auto work = std::move(queue->front());
							queue->erase(queue->begin());
							work();
						}
			};
			std::error_code error;
			const auto root = system_fixtures::fixture_folder(L"iw30-task-panels");
			std::filesystem::remove_all(root, error);
			std::filesystem::create_directories(root, error);
			for (const auto* name : {L"a.txt", L"b.txt", L"file-001.txt"})
				std::ofstream(root / name, std::ios::binary) << "content";
			struct Cleanup
			{
				std::filesystem::path root;
				~Cleanup()
				{
					std::error_code ignored;
					std::filesystem::remove_all(root, ignored);
				}
			} cleanup{root};
			const auto named = [](const ui::ControlPanel& panel, const std::wstring_view label)
			{
				const auto found = std::ranges::find(panel.controls(), label, &ui::Control::label);
				return found == panel.controls().end() ? nullptr : &*found;
			};

			const auto renamePane = make_task<TaskRename>(executor);
			auto& rename = renamePane->host();
			rename.set_targets({root / L"a.txt", root / L"b.txt"});
			rename.attach({});
			place_pane(*renamePane, {0, 0, 1000, 700});
			rename.initialize();
			drain();
			const auto& panel = rename.panel();
			const auto& controls = panel.controls();
			const bool opens = controls.size() > 4 && controls[0].kind == ui::ControlKind::card &&
			                   controls[0].label == L"Rename files" && controls[0].icon == icon_index::rename &&
			                   !controls[0].text.empty() && controls[1].kind == ui::ControlKind::custom &&
			                   controls[2].label == L"2 items will be copied with new names." &&
			                   controls[3].kind == ui::ControlKind::separator;
			reporter.check(opens,
			               L"a task's panel opens with its card, the selection's thumbnails, what will happen to "
			               L"it and a divider");
			RecordingDraw draw;
			rename.on_window_paint(draw);
			const auto* cardTitle = draw.find_text(L"Rename files");
			reporter.check(cardTitle && cardTitle->font == render::font_face::title,
			               L"the card names the task in the title font");
			const auto* block = named(panel, L"Block run");
			const auto* skip = named(panel, L"Skip");
			const auto* autoRename = named(panel, L"Auto-rename");
			const bool radios = block && skip && autoRename && block->kind == ui::ControlKind::radio &&
			                    skip->kind == ui::ControlKind::radio && autoRename->kind == ui::ControlKind::radio &&
			                    block->group == skip->group && skip->group == autoRename->group &&
			                    autoRename->checked && !block->checked && !skip->checked && !named(panel, L"Replace");
			const bool noChoice = std::ranges::none_of(controls, [](const ui::Control& control)
			{ return control.kind == ui::ControlKind::choice; });
			reporter.check(radios && noChoice, L"a taken name is resolved by the Block run, Skip and Auto-rename radio "
			                                   L"buttons, Auto-rename chosen, and never Replace");
			const auto row_of = [&rename](const std::wstring_view source) -> const tasks::TaskRow*
			{
				const auto& rows = rename.plan().rows;
				const auto found = std::ranges::find_if(rows, [source](const tasks::TaskRow& row)
				{ return row.source.filename() == source; });
				return found == rows.end() ? nullptr : &*found;
			};
			const auto* taken = row_of(L"a.txt");
			reporter.check(rename.plan().can_run() && taken && taken->state == tasks::RowState::ready &&
			                   taken->destination.filename() == L"file-001 (2).txt",
			               L"Auto-rename gives a copy whose name is taken a free one");
			const auto* fresh = draw.find_text(L"file-002.txt");
			const auto arrow = ::ui::icon_to_utf8(icon_index::forward);
			const bool arrowed = std::ranges::any_of(draw.texts, [&arrow](const auto& entry)
			{ return entry.text == arrow && entry.font == render::font_face::icons; });
			reporter.check(fresh && fresh->color == theme::to_color(ui::accent_text()) && arrowed,
			               L"the review shows each new name in the accent, after an arrow");
			const bool skipped = rename.set_control(L"Skip", L"true");
			drain();
			taken = row_of(L"a.txt");
			reporter.check(skipped && taken && taken->state == tasks::RowState::skipped && rename.plan().can_run() &&
			                   rename.status_line().starts_with(L"2 items will be copied with new names.") &&
			                   rename.status_line().find(L"1 item will be skipped because the destination exists.") !=
			                       std::wstring::npos,
			               L"choosing Skip analyses again, skips the taken name and says so on the status bar");
			rename.set_control(L"Block run", L"true");
			drain();
			taken = row_of(L"a.txt");
			reporter.check(taken && taken->state == tasks::RowState::blocked && !rename.plan().can_run() &&
			                   named(panel, L"Block run")->checked && !named(panel, L"Skip")->checked,
			               L"choosing Block run blocks the run while a name is taken");
			const auto commands = rename.commands();
			reporter.check(commands.size() == 3 && commands.front()->command()->icon == icon_index::refresh &&
			                   commands.back()->command()->icon == icon_index::play &&
			                   commands.back()->command()->text == "Create copies" &&
			                   !commands.back()->command()->highlight,
			               L"the status bar ends with Refresh, then the run command named for the copies it makes");
			rename.dispose();

			const auto convertPane = make_task<TaskConvert>(executor);
			auto& convert = convertPane->host();
			convert.set_targets({root / L"photo.jpg"});
			convert.attach({});
			const auto* convertCard = convert.panel().controls().empty() ? nullptr : &convert.panel().controls()[0];
			reporter.check(convertCard && convertCard->kind == ui::ControlKind::card &&
			                   convertCard->label == L"Convert" &&
			                   named(convert.panel(), L"photo.jpg will be converted and copied to a folder."),
			               L"Convert's card and a single item's summary name what it does to that item");
			convert.dispose();

			reporter.section(L"Edit's tools and filmstrip");
			files::DecodedImage picture;
			picture.width = picture.originalWidth = 48;
			picture.height = picture.originalHeight = 32;
			picture.pixels.assign(48 * 32, 0xff3080c0);
			const auto first = root / L"first.png";
			const auto second = root / L"second.png";
			const bool saved = files::save_image(picture, first, files::ImageSaveFormat::png) &&
			                   files::save_image(picture, second, files::ImageSaveFormat::png);
			const auto editPane = make_task<TaskEdit>();
			auto& edit = editPane->host();
			edit.set_targets({first, second});
			edit.set_photo(first);
			edit.attach({});
			const bool editing = saved;
			place_pane(*editPane, {0, 0, 1000, 700});
			RecordingDraw tools;
			edit.on_window_paint(tools);
			const auto& editPanel = edit.panel();
			const auto* straighten = named(editPanel, L"Straighten");
			const auto* colour = named(editPanel, L"Colour");
			const auto* straightenTitle = tools.find_text(L"Straighten");
			const bool titled = straighten && colour && straighten->kind == ui::ControlKind::heading &&
			                    colour->kind == ui::ControlKind::heading && straighten->icon != icon_index::none &&
			                    colour->icon != icon_index::none && straightenTitle &&
			                    straightenTitle->font == render::font_face::title;
			reporter.check(editing && !editPanel.controls().empty() &&
			                   editPanel.controls()[0].kind == ui::ControlKind::card &&
			                   editPanel.controls()[0].label == L"Edit" && titled,
			               L"Edit opens with its card, and Straighten and Colour are titled with their symbols");
			std::vector<const ui::Control*> geometry;
			for (const auto* label : {L"Rotate left", L"Rotate right", L"Auto straighten", L"Detect document",
			                          L"Corners", L"Crop", L"Reset crop", L"Reset"})
				geometry.push_back(named(editPanel, label));
			const bool oneRow = std::ranges::all_of(geometry, [&geometry](const ui::Control* control)
			{
				return control && control->symbolOnly && control->kind == ui::ControlKind::button &&
				       control->hit.y == geometry.front()->hit.y && !control->hit.is_empty();
			});
			reporter.check(oneRow && !tools.find_text(L"Rotate left") && !tools.find_text(L"Reset crop"),
			               L"the straighten tools, crop and corners among them, are one row of symbols named only in "
			               L"their bubbles");
			const auto glyph = ::ui::icon_to_utf8(icon_index::photo);
			const auto placeholders_in = [&glyph](const RecordingDraw& drawn)
			{
				return std::ranges::count_if(drawn.texts, [&glyph](const auto& entry)
				{ return entry.text == glyph && entry.font == render::font_face::icons; });
			};
			const auto placeholders = [&edit, &placeholders_in]
			{
				RecordingDraw strip;
				edit.on_window_paint(strip);
				return placeholders_in(strip);
			};
			reporter.check(tools.find_text(L"first.png") && tools.find_text(L"second.png") &&
			                   placeholders_in(tools) == 2,
			               L"the filmstrip names each photo under its tile, a placeholder standing in for its picture");
			reporter.check(media_fixtures::wait_until([&placeholders] { return placeholders() == 0; },
			                                          std::chrono::seconds(5)),
			               L"the filmstrip shows each photo's own picture once it is decoded");
			edit.dispose();
		}

		void test_path_shortening(Reporter& reporter)
		{
			reporter.section(L"ui::path_ellipsis");
			const auto measure = [](const std::wstring_view text)
			{
				return RecordingDraw::width(text);
			};
			const std::wstring longPath = L"C:\\Users\\zac\\Pictures\\Holiday\\IMG_0001.jpg";
			reporter.check(ui::path_ellipsis(longPath, 420, measure) == longPath, L"a path that fits is drawn whole");
			reporter.check(ui::path_ellipsis(longPath, 300, measure) == L"C:\\Users\\zac\\P...\\IMG_0001.jpg",
			               L"a long path loses the end of its folders rather than its file name");
			constexpr std::wstring_view kept = L"...\\IMG_0001.jpg";
			bool namesKept = true;
			for (int width = RecordingDraw::width(kept); width < RecordingDraw::width(longPath); width += 10)
			{
				const auto shown = ui::path_ellipsis(longPath, width, measure);
				namesKept = namesKept && shown.ends_with(kept) && measure(shown) <= width &&
				            longPath.starts_with(std::wstring_view(shown).substr(0, shown.size() - kept.size()));
			}
			reporter.check(
				namesKept,
				L"at every width that can hold it the whole file name stays, behind as much of the folder as fits");
			reporter.check(ui::path_ellipsis(longPath, 150, measure) == L"IMG_0001.jpg",
			               L"a file name with no room for the ellipsis before it is shown alone");
			reporter.check(ui::path_ellipsis(longPath, 100, measure) == L"IMG_000...",
			               L"a file name wider than its cell is shortened at its end");
			reporter.check(ui::path_ellipsis(L"Holiday photo.jpg", 100, measure) == L"Holiday...",
			               L"text without a folder is shortened at its end");
			reporter.check(ui::path_ellipsis(L"C:\\Photos\\Converted\\", 160, measure) == L"C:...\\Converted\\",
			               L"a trailing separator still keeps the last folder name");
			// Linux's wide characters hold whole code points, so only Windows has surrogate pairs to keep together.
			if constexpr (sizeof(wchar_t) == 2)
				reporter.check(ui::path_ellipsis(L"C:\\\U0001F600\U0001F600\U0001F600\\a.jpg", 130, measure) ==
				                   L"C:\\...\\a.jpg",
				               L"shortening never separates the halves of a surrogate pair");

			reporter.section(L"Read-only folder fields");
			{
				RecordingDraw draw;
				const ui::CanvasRenderer renderer(draw);
				ui::ControlPanel fields;
				ui::Control folder;
				folder.id = 1;
				folder.kind = ui::ControlKind::folder;
				folder.label = L"Destination folder";
				folder.text = L"C:\\Users\\zac\\Pictures\\Converted for the web";
				fields.add(std::move(folder));
				ui::Control typed;
				typed.id = 2;
				typed.kind = ui::ControlKind::text;
				typed.label = L"Longest side (pixels)";
				typed.text = L"1920";
				fields.add(std::move(typed));
				fields.layout({0, 0, 300, 200}, renderer);
				fields.draw(renderer);
				const auto faceColor = theme::color_of(theme::Role::face);
				const auto windowColor = theme::color_of(theme::Role::window);
				reporter.check(
					draw.fill_of(fields.text_bounds(1)) == theme::to_color(faceColor) &&
						draw.fill_of(fields.text_bounds(2)) == theme::to_color(windowColor),
					L"a folder field, which only Browse... changes, is drawn read-only unlike an editable field");
				const auto* folderText = draw.find_ending(L"Converted for the web");
				reporter.check(folderText && folderText->text.size() < 43 && draw.find_text(L"1920"),
				               L"a long folder path keeps the chosen folder's own name in view");
			}

			reporter.section(L"Convert review keeps file names visible");
			std::vector<core::move_only_function<void()>> background, uiQueue;
			::platform::executor executor;
			executor.background = [&background](core::move_only_function<void()> work)
			{
				background.push_back(std::move(work));
				return true;
			};
			executor.foreground = [&uiQueue](core::move_only_function<void()> work)
			{
				uiQueue.push_back(std::move(work));
				return true;
			};
			const auto drain = [](std::vector<core::move_only_function<void()>>& queue)
			{
				while (!queue.empty())
				{
					auto work = std::move(queue.front());
					queue.erase(queue.begin());
					work();
				}
			};
			// None of these exist. Review still lists the paths it would read and write, and those
			// paths are all this section draws.
			const auto folder = std::filesystem::current_path() / L"iw30-review-paths" /
			                    L"a folder whose name is far too long for the Source column";
			const std::vector<std::filesystem::path> sources{folder / L"first photo.jpg", folder / L"second photo.jpg"};
			const auto destination = folder.parent_path() / L"a destination folder far too long for its column";
			const auto viewPane = make_task<TaskConvert>(executor);
			auto& view = viewPane->host();
			view.set_targets(sources);
			view.set_initial_destination(destination);
			view.attach({});
			place_pane(*viewPane, {0, 0, 1000, 700});
			view.initialize();
			drain(background);
			drain(uiQueue);
			const auto& rows = view.plan().rows;
			reporter.check(!view.busy() && rows.size() == sources.size(),
			               L"the review lists one row for each selected photo");
			// A cell's text cut at its end: what it starts with, and "...".
			const auto ends_shortened = [](const RecordingDraw& drawn, const std::wstring& value)
			{
				const auto whole = desktop::utf8(value);
				return std::ranges::any_of(drawn.texts, [&whole](const auto& entry)
				{
					return entry.text == whole || (entry.text.ends_with("...") && entry.text.size() > 3 &&
					                               whole.starts_with(entry.text.substr(0, entry.text.size() - 3)));
				});
			};
			RecordingDraw draw;
			view.on_window_paint(draw);
			bool namesShown = !rows.empty();
			bool changesEnd = !rows.empty();
			for (const auto& row : rows)
			{
				for (const auto& cellPath : {row.source, row.destination})
					namesShown = namesShown && draw.find_ending(shortened_tail(cellPath)) &&
					             !draw.find_text(cellPath.wstring());
				changesEnd = changesEnd && row.state == tasks::RowState::blocked && !row.change.empty() &&
				             ends_shortened(draw, row.change);
			}
			reporter.check(namesShown,
			               L"Source and Destination cells too narrow for their paths still show each whole file name");
			reporter.check(changesEnd, L"the Changes column, which holds no path, keeps its end ellipsis");
			// The folder's own name is wider than the field, so the field shows as much of the name as fits rather than
			// the start of the path.
			const auto destinationName = desktop::utf8(destination.filename().wstring());
			reporter.check(std::ranges::any_of(draw.texts, [&destinationName](const auto& entry)
			{ return entry.text.starts_with(destinationName.substr(0, 13)); }),
			               L"the Destination folder field keeps the chosen folder's own name in view");
		}

		void test_text_input(Reporter& reporter)
		{
			reporter.section(L"Drawn text field");
			std::vector<std::wstring> changes;
			int accepted = 0, escaped = 0, forwards = 0, backwards = 0;
			ui::TextField::Options options;
			options.text = L"photo";
			options.cueBanner = L"Name";
			options.changed = [&changes](const std::wstring& text)
			{
				changes.push_back(text);
			};
			options.accepted = [&accepted]
			{
				++accepted;
			};
			options.escaped = [&escaped]
			{
				++escaped;
			};
			options.tabbed = [&forwards, &backwards](const bool back)
			{
				++(back ? backwards : forwards);
			};
			// With no window to draw in, the field is driven as a frame drives it.
			auto input = std::make_unique<ui::TextField>(1, std::move(options));
			const auto edit = input->control();
			reporter.check(edit && input->text() == L"photo", L"a text field starts with the text it is given");
			if (!edit) return;
			input->set_text(L"name");
			reporter.check(input->text() == L"name" && changes.empty(),
			               L"text the owner sets is its own, not a change to report");

			TestControlHost host;
			host.tree.elements.push_back(edit);
			const auto manager = std::make_unique<::ui::input_manager>(host);
			edit->layout(host.measureContext, {0, 0, 200, 24});
			manager->layout();
			manager->keyboard_focus(true);
			input->set_focus();
			reporter.check(input->has_focus() && manager->is_typing(), L"a text field takes the keyboard for typing");
			manager->key_down(::platform::key::end, {});
			manager->text_input("s");
			manager->key_down(::platform::key::backspace, {});
			reporter.check(changes == std::vector<std::wstring>{L"names", L"name"} && input->text() == L"name",
			               L"typing and Backspace report each change");
			manager->key_down(::platform::key::enter, {});
			manager->key_down(::platform::key::escape, {});
			manager->key_down(::platform::key::tab, {});
			manager->key_down(::platform::key::tab, {.shift = true});
			reporter.check(accepted == 1 && escaped == 1 && forwards == 1 && backwards == 1 && input->has_focus(),
			               L"Return, Escape, Tab and Shift-Tab go to the field's owner, which keeps the keyboard");
			input->show(false);
			reporter.check(!input->has_focus(), L"a hidden text field lets go of the keyboard");

			host.tree.elements.clear();
			input.reset();
			reporter.check(manager->focused() == nullptr,
			               L"destroying a text field clears focus and unregisters its control");
			manager->key_down(::platform::key::enter, {});
			manager->text_input("x");
			reporter.check(accepted == 1 && changes.size() == 2,
			               L"a text field's callbacks cannot reach its owner once it has gone");
			manager->detach();
		}

		void test_control_panel(Reporter& reporter)
		{
			reporter.section(L"ui::ControlPanel");
			ui::ControlPanel panel;
			panel.set_dpi(96);
			int changes = 0;
			const auto counted = [&changes]
			{
				++changes;
			};

			ui::Control first;
			first.id = 1;
			first.kind = ui::ControlKind::radio;
			first.label = L"First";
			first.group = 7;
			first.checked = true;
			first.changed = counted;
			panel.add(std::move(first));

			ui::Control second;
			second.id = 2;
			second.kind = ui::ControlKind::radio;
			second.label = L"Second";
			second.group = 7;
			second.changed = counted;
			panel.add(std::move(second));

			ui::Control slider;
			slider.id = 3;
			slider.kind = ui::ControlKind::slider;
			slider.label = L"Quality";
			slider.minimum = 0;
			slider.maximum = 100;
			slider.value = 50;
			slider.changed = counted;
			panel.add(std::move(slider));

			ui::Control unrelated;
			unrelated.id = 4;
			unrelated.kind = ui::ControlKind::radio;
			unrelated.label = L"Other group";
			unrelated.group = 8;
			unrelated.checked = true;
			panel.add(std::move(unrelated));

			panel.set_checked(2, true);
			reporter.check(panel.find(2)->checked && !panel.find(1)->checked,
			               L"choosing a radio clears the others in its group");
			reporter.check(panel.find(4)->checked, L"another radio group is left alone");

			panel.set_value(3, 500);
			reporter.check(panel.find(3)->value == 100, L"a slider value is clamped to its range");
			panel.set_value(3, -20);
			reporter.check(panel.find(3)->value == 0, L"a slider value is clamped at the minimum");

			panel.set_enabled(3, false);
			reporter.check(!panel.find(3)->enabled, L"a control can be disabled");
			reporter.check(panel.find(99) == nullptr, L"an unknown control id finds nothing");

			{
				// Ten pixels a character, sixteen a line: enough to lay out without a window.
				RecordingDraw draw;
				const ui::CanvasRenderer renderer(draw);
				ui::ControlPanel listing;
				ui::Control label;
				label.id = 1;
				label.kind = ui::ControlKind::label;
				label.label = L"Folders:\nC:\\A \u2192 Remote\\A\nC:\\B \u2192 Remote\\B";
				listing.add(std::move(label));
				listing.layout({0, 0, 400, 400}, renderer);
				const auto& lines = listing.find(1)->wrapped;
				reporter.check(lines.size() == 3 && lines[1] == L"C:\\A \u2192 Remote\\A",
				               L"a label starts a new line at every explicit line break");
				listing.layout({0, 0, 60, 400}, renderer);
				reporter.check(listing.find(1)->wrapped.size() > 3,
				               L"each explicit line still wraps at word boundaries when narrow");
			}

			// Hit testing needs laid-out bounds, which only a renderer can supply, so the
			// geometry is set directly here.
			panel.find(1)->hit = {0, 0, 100, 20};
			panel.find(2)->hit = {0, 20, 100, 20};
			panel.set_enabled(3, true);
			panel.find(3)->hit = {0, 40, 100, 20};
			changes = 0;
			reporter.check(panel.mouse_down({50, 5}), L"a click inside a control is handled");
			reporter.check(panel.find(1)->checked && !panel.find(2)->checked && changes == 1,
			               L"clicking a radio selects it and reports one change");
			changes = 0;
			panel.mouse_down({50, 5});
			reporter.check(changes == 0, L"clicking the radio that is already on reports no change");
			reporter.check(!panel.mouse_down({500, 500}), L"a click outside every control is not handled");
			panel.mouse_down({95, 45});
			reporter.check(panel.find(3)->value > 80 && panel.dragging(),
			               L"pressing near the right of a slider sets a high value and starts a drag");
			panel.mouse_up({95, 45});
			reporter.check(!panel.dragging(), L"releasing the mouse ends the drag");

			panel.focus(0);
			reporter.check(panel.focus_next() && panel.focused_id() == 1,
			               L"Tab focus begins with the first interactive control");
			panel.set_enabled(2, false);
			reporter.check(panel.focus_next() && panel.focused_id() == 3, L"Tab focus skips disabled controls");
			ui::KeyInput key;
			key.key = ::platform::key::home;
			panel.key(key);
			key.key = ::platform::key::right;
			panel.key(key);
			reporter.check(panel.find(3)->value == 1,
			               L"a focused slider supports Home and precise arrow-key adjustment");
			key.key = ::platform::key::end;
			panel.key(key);
			key.key = ::platform::key::right;
			reporter.check(panel.key(key) && panel.find(3)->value == 100,
			               L"a slider consumes arrow keys at its bound instead of scrolling the review");
			panel.focus(1);
			key.key = ::platform::key::space;
			changes = 0;
			panel.key(key);
			reporter.check(changes == 0, L"Space on the selected radio does not spuriously reanalyze");
			panel.set_enabled(2, true);
			panel.focus(2);
			panel.key(key);
			reporter.check(panel.find(2)->checked && !panel.find(1)->checked && changes == 1,
			               L"keyboard activation selects a radio exclusively and notifies once");
			key.key = ::platform::key::left;
			panel.key(key);
			reporter.check(panel.focused_id() == 1 && panel.find(1)->checked && !panel.find(2)->checked &&
			                   panel.find(4)->checked,
			               L"radio arrow navigation stays inside its exclusive group");

			ui::Control choice;
			choice.id = 5;
			choice.kind = ui::ControlKind::choice;
			choice.choices = {L"First", L"Second", L"Third"};
			choice.changed = counted;
			panel.add(std::move(choice));
			panel.focus(5);
			key.key = ::platform::key::end;
			panel.key(key);
			reporter.check(panel.find(5)->value == 2, L"choices can be selected without opening a mouse popup");
			key.key = ::platform::key::up;
			panel.key(key);
			reporter.check(panel.find(5)->value == 1, L"Up selects the preceding choice in display order");
			reporter.check(!panel.focus_next() && panel.focused_id() == 0,
			               L"Tab past the final control releases focus to the review surface");
			reporter.check(panel.focus_next(true) && panel.focused_id() == 5,
			               L"Shift-Tab enters the controls at their last interactive row");

			panel.mouse_down({50, 45});
			panel.set_interactive(false);
			changes = 0;
			reporter.check(!panel.dragging() && !panel.mouse_down({50, 5}) && !panel.key(key) && changes == 0,
			               L"a running task disables keyboard and mouse changes and ends an active slider drag");
			panel.set_interactive(true);
			panel.mouse_down({50, 45});
			panel.set_enabled(3, false);
			reporter.check(!panel.dragging(), L"disabling the dragged control cancels its mouse state");

			panel.set_enabled(3, true);
			panel.find(3)->minimum = -2000000000;
			panel.find(3)->maximum = 2000000000;
			panel.mouse_down({95, 45});
			reporter.check(panel.find(3)->value == 2000000000,
			               L"wide slider ranges do not overflow during pointer-value conversion");
			panel.mouse_up({});

			ui::Control rebuilding;
			rebuilding.id = 6;
			rebuilding.kind = ui::ControlKind::checkBox;
			rebuilding.hit = {0, 100, 100, 20};
			rebuilding.changed = [&panel, &changes]
			{
				panel.clear();
				++changes;
				ui::Control replacement;
				replacement.id = 7;
				replacement.kind = ui::ControlKind::button;
				panel.add(std::move(replacement));
			};
			panel.add(std::move(rebuilding));
			changes = 0;
			panel.mouse_down({20, 105});
			reporter.check(
				changes == 1 && panel.find(7) && panel.focused_id() == 0 && panel.hot_id() == 0 && !panel.dragging(),
				L"a change callback can rebuild the panel without destroying the executing callback or keeping stale focus");
		}
	}

	// Help's pages are written for the browser from the copies the executable embeds.
	void test_embedded_help(Reporter& reporter)
	{
		reporter.section(L"Embedded help pages are written out for the browser");
		const auto page = help::prepare_pages();
		std::error_code error;
		reporter.check(!page.empty() && page.filename() == "iw30.html" &&
		                   std::filesystem::is_regular_file(page, error) &&
		                   std::filesystem::is_directory(page.parent_path() / "images", error),
		               L"the executable carries the help pages and writes them out, with their pictures");
		if (page.empty()) return;
		const auto written = std::filesystem::last_write_time(page, error);
		reporter.check(help::prepare_pages() == page && std::filesystem::last_write_time(page, error) == written,
		               L"an identical copy is reused rather than rewritten");
		const auto size = std::filesystem::file_size(page, error);
		std::ofstream(page, std::ios::binary | std::ios::trunc) << "tampered";
		reporter.check(help::prepare_pages() == page && std::filesystem::file_size(page, error) == size,
		               L"a page whose bytes differ is replaced");
		bool temporary = false;
		for (const auto& entry : std::filesystem::recursive_directory_iterator(page.parent_path(), error))
			temporary = temporary || entry.path().extension() == ".tmp";
		reporter.check(!temporary, L"preparing help leaves no temporary files behind");
	}

	void test_temp_base_scope(Reporter& reporter)
	{
		const auto previous = system_fixtures::TempBaseScope::active_base();
		const auto alternate = system_fixtures::fixture_folder(L"iw30-temp-base");
		std::error_code error;
		const bool created = !alternate.empty() && std::filesystem::create_directory(alternate, error);
		reporter.check(created && !error, L"TempBaseScope test reserves a scratch base folder");
		if (!created || error) return;
		struct Cleanup
		{
			std::filesystem::path path;
			~Cleanup()
			{
				std::error_code ignored;
				std::filesystem::remove_all(path, ignored);
			}
		} cleanup{alternate};

		const auto alternateFolder = desktop::folder_path(alternate);
		const auto scopedMatches = [&]
		{
			const system_fixtures::TempBaseScope scopedBase(alternateFolder);
			::platform::test::temp_files scoped;
			const auto parent = ::platform::to_stream_path(scoped.folder()).parent_path();
			const bool redirected = system_fixtures::TempBaseScope::active_base() == alternateFolder &&
			                        paths::equal(parent, alternate);
			return redirected;
		}();
		reporter.check(scopedMatches, L"TempBaseScope redirects temp_files inside its scope");
		reporter.check(system_fixtures::TempBaseScope::active_base() == previous,
		               L"TempBaseScope restores the tracked base on scope exit");

		::platform::test::temp_files restored;
		const auto expectedBase = ::platform::to_stream_path(previous.is_empty() ? ::platform::temp_folder()
		                                                                         : previous);
		reporter.check(paths::equal(::platform::to_stream_path(restored.folder()).parent_path(), expectedBase),
		               L"temp_files uses the restored previous base after TempBaseScope exits");
	}

	// The suite, with its settings and undo storage held in scopes that close before run_all removes the run's folder.
	void run_suite(Reporter& reporter, const bool skipClipboard)
	{
		// Nothing the tests change reaches the settings beside the executable: theirs are kept in a folder of their
		// own, removed once they have run.
		const auto settingsFolder = system_fixtures::fixture_folder(L"iw30-suite-settings");
		reporter.check(!settingsFolder.empty(), L"the test suite keeps its settings in a folder of its own");
		if (settingsFolder.empty()) return;
		struct SettingsScope
		{
			std::filesystem::path folder;
			~SettingsScope()
			{
				::platform::use_settings_folder(settings::folder());
				std::error_code ignored;
				std::filesystem::remove_all(folder, ignored);
			}
		} settingsScope{settingsFolder};
		::platform::use_settings_folder(desktop::folder_path(settingsFolder));
		if (skipClipboard) emit(L"[ SKIP ] clipboard preferred file operation (manual validation requested)\n");

		const auto root = system_fixtures::fixture_folder(L"iw30-suite-history");
		std::error_code error;
		const bool created = !root.empty() && std::filesystem::create_directory(root, error);
		reporter.check(created && !error, L"the test suite reserves its own undo storage");
		if (!created || error) return;
		{
			struct Cleanup
			{
				std::filesystem::path root;
				Reporter& reporter;
				~Cleanup()
				{
					std::error_code failure;
					std::filesystem::remove_all(root, failure);
					reporter.check(!failure, L"all test-owned undo recovery data is removed after its history closes");
				}
			} cleanup{root, reporter};
			undo::History fixture(root / L"history");
			undo::ScopedHistory selected(fixture);
			MainWindowAccess noFileHistory;
			MainWindowAccess withFileHistory(&fixture);
			reporter.check(!noFileHistory.can_undo() && withFileHistory.can_undo() == fixture.can_undo(),
			               L"file Undo is an explicit window dependency rather than an uninitialized global lookup");

			test_startup_dispatch(reporter);
			if (!skipClipboard) test_clipboard_file_operation(reporter);
			test_mode_bar(reporter);
			test_main_window_host(reporter);
			test_canvas_refresh(reporter);
			test_browser_keys(reporter);
			test_folder_scan_completion(reporter);
			test_color(reporter);
			test_appearance(reporter);
			test_dpi_metrics(reporter);
			test_commands(reporter);
			test_main_menu(reporter);
			test_agent(reporter);
			test_places(reporter);
			test_display_model(reporter);
			test_window_bars(reporter);
			test_updates(reporter);
			test_crash_reports(reporter);
			test_breadcrumbs(reporter);
			test_item_count(reporter);
			test_supported_images(reporter);
			test_selection_model(reporter);
			test_marquee(reporter);
			test_collection_state(reporter);
			test_navigation_history(reporter);
			test_parent_folder(reporter);
			test_geometry(reporter);
			test_collage_layout(reporter);
			test_flex_layout(reporter);
			test_vertical_scroll(reporter);
			test_zoom_model(reporter);
			test_other_screen(reporter);
			test_loading_model(reporter);
			test_image_resampler(reporter);
			test_pixel_blending(reporter);
			test_folder_scan(reporter);
			test_folder_items(reporter);
			test_photo_metadata(reporter);
			test_selection_stack_text(reporter);
			test_panel_text_keyboard(reporter);
			test_image_downsample(reporter);
			test_image_save_options(reporter);
			test_embedded_help(reporter);
			test_task_plan(reporter);
			test_task_run_plan(reporter);
			test_task_runner(reporter);
			test_file_services(reporter);
			test_media(reporter);
			test_rename_tokens(reporter);
			test_convert_sizing(reporter);
			test_tools_configuration(reporter);
			test_rename_staging(reporter);
			test_image_edits(reporter);
			test_image_edit_pixels(reporter);
			test_photo_geometry(reporter);
			test_document_detection(reporter);
			test_bundled_webp(reporter);
			test_photo_orientation(reporter);
			test_metadata_carry(reporter);
			test_auto_adjustments(reporter);
			test_edit_naming(reporter);
			test_control_panel(reporter);
			test_text_input(reporter);
			test_folder_tree(reporter);
			test_path_shortening(reporter);
			test_fullscreen_strip(reporter);
			test_items_groups(reporter);
			test_items_scrollbar_map(reporter);
			test_browse_playback(reporter);
			test_retro_previews(reporter);
			test_playback_options(reporter);
			test_edit_panel(reporter);
			test_task_panels(reporter);
			test_temp_base_scope(reporter);
			test_undo(reporter);
		}
	}

	int run_all(const bool skipClipboard)
	{
		Reporter reporter;
		emit(L"ImageWalker 3.0 self-tests\n");
		// The run's folder is made beside the executable, where ctest runs the suite and its Undo tests have always
		// renamed whole folders; the temp folder only where that cannot be written.
		const auto beside = ::platform::known_path(::platform::known_folder::running_app_folder);
		std::optional<system_fixtures::TempBaseScope> tempBase;
		if (::platform::is_writable(beside)) tempBase.emplace(beside);
		run_suite(reporter, skipClipboard);
		// Every fixture is made in the run's own folder, removed here whether or not its test removed it.
		for (const auto& failure : system_fixtures::run_files.delete_temps())
		{
			const auto message = L"the run's own folder is removed: " + desktop::wide(failure);
			reporter.check(false, message.c_str());
		}

		emit(std::format(L"[ DONE ] {} checks, {} failure(s)\n", reporter.total(), reporter.failures()));
		return reporter.failures();
	}
}
