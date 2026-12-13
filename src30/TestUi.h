// ImageWalker by Zac Walker
// What the window's tests stand in for: frames that record what is asked of them in place of the windows libdesktop
// makes - placing the panes of their hosts' trees as a window does - the application and the host a headless window
// needs, and the window's and canvas's own state.

#pragma once

#include "MainWindow.h"

#include <libdesktop/ui/controls.h>
#include <libdesktop/ui/elements.h>
#include <libdesktop/ui/input_manager.h>
#include <libdesktop/ui/pane.h>
#include <libdesktop/ui/selectable_text.h>
#include <libdesktop/ui/test_support.h>

#include <functional>
#include <string>

namespace iw::tests
{
	// What a window does once its host is laid out: each pane among the host's elements has its frame placed where the
	// element is, shown where the element is, and its own host laid out at that size - and the panes that host holds in
	// turn. A test's frames have no window to place a pane's frame in, so its frame stays one no window holds: it takes
	// its bounds, and the keyboard and repaints go nowhere.
	inline void place_panes(::ui::frame_host& host, render::measure_context& measure)
	{
		host.visit_elements([&measure](::ui::element& root, const core::pointi offset)
		{
			::ui::walk_tree(root, offset, true,
			                [&measure](::ui::element& element, const core::pointi origin, const bool shown, bool)
			{
				if (element.kind != ::ui::element_kind::pane) return;
				auto& pane = static_cast<::ui::pane&>(element);
				const auto placed = element.bounds.offset(origin);
				const bool visible = shown && !placed.is_empty();
				pane.frame().window_bounds(placed, visible);
				if (!visible) return;
				pane.host().on_window_layout(measure, placed.extent(), false);
				place_panes(pane.host(), measure);
			});
		});
	}

	// A pane a test holds outside any window, given bounds - in its element and its frame, shown - and its host laid
	// out there, as place_panes does for a window's.
	inline void place_pane(::ui::pane& pane, const core::recti bounds)
	{
		::ui::test::fake_measure_context measure;
		pane.bounds = bounds;
		pane.frame().window_bounds(bounds, true);
		pane.host().on_window_layout(measure, bounds.extent(), false);
		place_panes(pane.host(), measure);
	}

	// A host that draws nothing and hears nothing, for a frame a test needs only as a frame.
	class EmptyHost final : public ::ui::frame_host
	{
	public:
		void on_window_layout(render::measure_context&, core::sizei, bool) override {}
		void on_window_paint(render::draw_context&) override {}
	};

	// The palette the tests draw with, as it is when an application is made.
	struct KeptPalette
	{
		::ui::style::theme palette = ::ui::style::colors;
	};

	// The application a test's headless window belongs to: it takes nothing itself, and refuses to exit, so a window
	// asked to close leaves the run going. Making a ui::app installs libdesktop's own palette, so this puts back the one
	// the tests draw with.
	class TestApp final : private KeptPalette, public ::ui::test::fake_app
	{
	public:
		TestApp() { ::ui::style::set_palette(palette); }

		bool can_exit() override { return false; }
	};

	// What a test's headless window draws: nothing of its own, and the panes the test places in it, which it keeps, each
	// laid out where the test puts it, as a window's host lays out its panes for the window to place their frames.
	class PaneWindowHost final : public ::ui::frame_host
	{
	public:
		template <class Pane> Pane& place(std::unique_ptr<Pane> pane, const core::recti bounds)
		{
			auto& placed = *pane;
			panes_.emplace_back(std::move(pane), bounds);
			return placed;
		}

		void on_window_layout(render::measure_context& mc, core::sizei, bool) override
		{
			for (const auto& [pane, bounds] : panes_) pane->layout(mc, bounds);
		}
		void on_window_paint(render::draw_context&) override {}
		void visit_elements(core::function_ref<void(::ui::element&, core::pointi)> visit) override
		{
			for (const auto& placed : panes_) visit(*placed.first, {});
		}

	private:
		std::vector<std::pair<::ui::pane_ptr, core::recti>> panes_;
	};

	// A frame that records what its host asks of it - where it is, whether it shows, the keyboard, repaints, closes -
	// in place of a window. It draws host, which outlives it. The frames made in it are frames like it, each its
	// maker's to keep, which it knows by id; its layout places its host's panes as a window does.
	class RecordingFrame final : public ::ui::null_frame
	{
	public:
		explicit RecordingFrame(::ui::frame_host& drawn) : host(drawn) {}

		::ui::frame_host& host;
		::ui::frame_style style;
		::ui::frame_id parent = 0;
		std::vector<::ui::frame_id> children;
		core::recti bounds{0, 0, 1000, 700};
		std::string shownTitle;
		double scale{1.0};
		bool visible{true};
		bool focused{};
		bool fullscreen{};
		bool maximized{};
		bool destroyed{};
		bool refuseChild{};
		bool captured{};
		int invalidations{};
		int closes{};
		int fullscreenChanges{};
		int layouts{};

		::ui::frame_host* listener() const override { return destroyed ? nullptr : &host; }
		std::string title() const override { return shownTitle; }
		void title(const std::string_view value) override { shownTitle = value; }
		void destroy() override
		{
			if (destroyed) return;
			destroyed = true;
			visible = false;
			host.send_event(::ui::destroy_event{});
		}
		void focus() override
		{
			auto* root = this;
			while (auto* const above = of(root->parent)) root = above;
			root->clear_focus();
			focused = true;
		}
		bool is_visible() const override { return visible && !destroyed; }
		bool has_focus() const override { return focused; }
		core::recti window_bounds() const override { return bounds; }
		void window_bounds(const core::recti value, const bool show) override
		{
			bounds = value;
			visible = show;
			layout();
		}
		core::pointi client_to_screen(const core::pointi loc) const override
		{
			const core::pointi inParent{loc.x + bounds.left, loc.y + bounds.top};
			const auto* const above = of(parent);
			return above ? above->client_to_screen(inParent) : inParent;
		}
		core::pointi screen_to_client(const core::pointi loc) const override
		{
			const auto origin = client_to_screen({});
			return {loc.x - origin.x, loc.y - origin.y};
		}
		core::sizei client_extent() const override { return {bounds.width(), bounds.height()}; }
		void show(const bool value) override { visible = value; }
		void capture_pointer(const bool value) override { captured = value; }
		void invalidate(core::recti = {}, bool = false) override { ++invalidations; }
		// Lays the host out at the frame's size and scale, and places the panes its elements name, as a window does.
		void layout() override
		{
			++layouts;
			if (destroyed) return;
			::ui::test::fake_measure_context measure;
			measure.scale_factor = scale;
			host.on_window_layout(measure, client_extent(), false);
			place_panes(host, measure);
		}
		void close(bool = false) override { ++closes; }
		bool is_enabled() const override { return true; }
		bool is_maximized() const override { return maximized; }
		bool is_occluded() const override { return !is_visible(); }
		double scale_factor() const override { return scale; }
		void sys_command(const ::platform::sys_command_type command) override
		{
			if (command == ::platform::sys_command_type::maximize) maximized = true;
			else if (command == ::platform::sys_command_type::restore) maximized = false;
		}
		void full_screen(const bool value) override
		{
			fullscreen = value;
			++fullscreenChanges;
		}
		::ui::frame_ptr create_frame(::ui::frame_host& drawn, const ::ui::frame_style& frameStyle) override
		{
			if (refuseChild) return nullptr;
			auto child = std::make_unique<RecordingFrame>(drawn);
			child->style = frameStyle;
			child->parent = id();
			child->scale = scale;
			child->bounds = {};
			children.push_back(child->id());
			return child;
		}

		// The recording frame with this id while it lives: one this made, or the one that made it.
		static RecordingFrame* of(const ::ui::frame_id frame)
		{
			return dynamic_cast<RecordingFrame*>(::ui::find_frame(frame));
		}

	private:
		void clear_focus()
		{
			focused = false;
			for (const auto child : children)
				if (auto* const made = of(child)) made->clear_focus();
		}
	};

	class ImageCanvasAccess
	{
	public:
		static media::Player* player(const ImageCanvas& canvas) { return canvas.player_.get(); }
		// What the canvas shows itself of a file that is neither a photo nor a video, and whether the screen saver waits.
		static RetroView* retro(const ImageCanvas& canvas) { return canvas.retro_.get(); }
		static bool holding_screen(const ImageCanvas& canvas) { return canvas.holdingScreen_; }
		static app::recti item_rect(const ImageCanvas& canvas, const int index) { return canvas.item_rect(index); }
		// The items' and media's scroll bars and splitter column.
		static const ::ui::scroller& items_scroller(const ImageCanvas& canvas) { return canvas.itemsScroller_; }
		static const ::ui::scroller& media_scroller(const ImageCanvas& canvas) { return canvas.mediaScroller_; }
		static app::recti splitter_bounds(const ImageCanvas& canvas) { return canvas.splitterBounds_; }
		static app::recti selection_stack_bounds(const ImageCanvas& canvas) { return canvas.selectionStackBounds_; }
		// The details of a file as its metadata reader hands them back, and the panel made again with them; or made
		// again as it is when what is selected or shown changes.
		static void show_metadata(ImageCanvas& canvas, const std::filesystem::path& path, files::Metadata md)
		{
			canvas.metadataCache_[path] = std::move(md);
			canvas.metadataOrder_.push_back(path);
			canvas.compose_properties();
		}
		static void compose_panel(ImageCanvas& canvas) { canvas.compose_properties(); }
		// The first text to read the selection panel holds, and where its content coordinates sit; none without one.
		static ::ui::selectable_text_hit panel_text(const ImageCanvas& canvas)
		{
			::ui::selectable_text_hit found;
			const std::function<void(::ui::element&, core::pointi)> find =
				[&found, &find](::ui::element& e, const core::pointi at)
			{
				if (found) return;
				if (e.element_content() == ::ui::content_kind::selectable_text)
				{
					found = {static_cast<::ui::selectable_text*>(&e), at};
					return;
				}
				e.visit_children([&](::ui::element& child) { find(child, at + e.children_offset()); });
			};
			if (canvas.selectionStack_) find(*canvas.selectionStack_, {0, -canvas.media_scroll_offset()});
			return found;
		}
		// Two videos compared: where the scrubber under them stands, a scrub of it to a place, and the blue at the
		// middle of each frame shown, first and second.
		static double compare_video_position(const ImageCanvas& canvas) { return canvas.compareVideoPos_; }
		static void scrub_compared_videos(ImageCanvas& canvas, const double position)
		{
			canvas.compareVideoPos_ = position;
			canvas.request_compare_video_frames(position);
		}
		static std::array<std::uint32_t, 2> compared_blues(const ImageCanvas& canvas)
		{
			const auto blue = [](const files::DecodedImage& image)
			{
				const auto middle = static_cast<size_t>(image.height / 2) * static_cast<size_t>(image.width) +
				                    static_cast<size_t>(image.width / 2);
				return image.width > 0 && image.height > 0 && middle < image.pixels.size()
				           ? image.pixels[middle] & 0xffu
				           : 0xffffu;
			};
			return {blue(canvas.initialImage_), blue(canvas.comparisonImage_)};
		}
		// A thumbnail for the item at index, as the thumbnail worker hands one back: width by height of one colour,
		// of a picture ten times its size.
		static void deliver_thumbnail(ImageCanvas& canvas, const size_t index, const int width, const int height,
		                              const std::uint32_t pixel)
		{
			if (index >= canvas.files_.size()) return;
			ImageCanvas::ThumbnailResult result;
			result.path = canvas.files_[index];
			result.generation = canvas.generation_;
			result.index = index;
			result.width = width;
			result.height = height;
			result.pixels.assign(static_cast<size_t>(width) * height, pixel);
			result.originalWidth = width * 10;
			result.originalHeight = height * 10;
			result.requestedEdge = height;
			canvas.apply_thumbnail(std::move(result));
		}
	};

	// The window in a frame of the test's, which the window keeps, made as attach makes it but without its settings, its
	// first folder or its tools: its switching, layout, commands and the task host below are MainWindow's own.
	class MainWindowAccess
	{
	public:
		// What the window draws in.
		enum class Frame
		{
			// A recording frame, which keeps what the window asks of it - to close, to go full screen - without doing
			// it, and places the panes in the window's tree without a window to place them in.
			recording,
			// A headless window over libdesktop's frame layer, which places the panes, gives them the keyboard and keeps
			// what they invalidate, as a window does.
			headless
		};

		explicit MainWindowAccess(undo::History* history = nullptr, const Frame drawn = Frame::recording) :
			application(drawn == Frame::headless ? std::make_unique<TestApp>() : nullptr),
			window(std::make_unique<MainWindow>(history)),
			root(drawn == Frame::recording ? &recording_frame(*window) : nullptr)
		{
			if (application) window->frame_ = ::ui::test::make_headless_window(*application, *window, {1000, 700});
		}
		MainWindowAccess(const MainWindowAccess&) = delete;
		MainWindowAccess& operator=(const MainWindowAccess&) = delete;
		~MainWindowAccess() { window->close_task(); }

		// The application a headless window belongs to, which outlives the window's frame; none for a recording frame.
		std::unique_ptr<TestApp> application;
		std::unique_ptr<MainWindow> window;
		// The recording frame the window draws in, which the window owns; none in a headless window.
		RecordingFrame* root;

		bool create()
		{
			window->create_commands();
			window->create_bars();
			window->ready_panes();
			window->update_bars();
			window->update_visibility();
			// The canvas has the keyboard to start with, as attach gives it, where there is a window to give it.
			if (application)
			{
				::ui::post_focus(window->frame(), true);
				window->canvas_->frame().focus();
			}
			return true;
		}

		// Whether the window's layout shows a pane: shown, where the window has room for it.
		static bool shows(const ::ui::pane& pane) { return pane.is_visible() && !pane.bounds.is_empty(); }
		bool canvas_shown() const { return shows(*window->canvas_); }
		bool modes_shown() const { return shows(*window->modeBar_); }
		bool tree_shown() const { return shows(*window->folderPane_); }
		bool task_shown() const { return window->task_ && shows(*window->task_); }
		// Where the task's pane is in the window.
		app::recti task_bounds() const { return window->task_ ? app::recti(window->task_->bounds) : app::recti{}; }
		// The panes the canvas and the task open draw in.
		::ui::pane& canvas_pane() { return *window->canvas_; }
		::ui::pane* task_pane() { return window->task_.get(); }
		// A point in the canvas, in its own pixels, on the screen.
		core::pointi canvas_to_screen(const core::pointi loc) const
		{
			const auto& placed = window->canvas_->bounds;
			return window->frame().client_to_screen({placed.left + loc.x, placed.top + loc.y});
		}
		app::recti center_bounds() const { return window->centerBounds_; }
		void set_file_operation_active(const bool active)
		{
			window->fileOperationActive_ = active;
			window->update_mode_bar();
			window->refresh_commands();
		}
		bool can_exit() const { return window->can_exit(); }
		bool splitter_visible() const { return window->treeSplitterBounds_.width > 0; }
		template <class Task> bool set_task(std::unique_ptr<TaskPane<Task>> task)
		{
			return window->set_task(std::move(task));
		}
		TaskView* task() const { return window->task(); }
		ImageCanvas& image_canvas() { return window->canvas(); }
		// What Edit would open: the focused or the one selected item it can edit, or nothing.
		std::filesystem::path editable_item() const { return window->editable_item(); }
		static ::platform::modal_definition about_dialog() { return MainWindow::about_dialog(); }
		void browse() { window->mode_bar_command({MainWindow::modeBrowse}); }
		void folders() { window->mode_bar_command({MainWindow::modeFolders}); }
		void fullscreen() { window->mode_bar_command({MainWindow::modeFullscreen}); }
		void set_fullscreen(const bool value) { window->set_fullscreen(value); }
		void exit() { window->request_exit(); }
		void resize(const core::recti value) { window->frame().window_bounds(value, true); }
		void information_progress() { window->update_information_progress(1, 2); }
		// The canvas reporting its thumbnails' progress, as its progress handler does.
		void thumbnail_progress(const size_t complete, const size_t total) { window->update_progress(complete, total); }
		bool fullscreen_state() const { return window->fullscreen_; }
		bool can_undo() const { return window->can_undo_last_action(); }
		void undo() { window->undo_last_action(); }
		// What the status bar says, and how far along its bar is: none where it shows no progress.
		std::string status_text() const { return window->statusBar_ ? window->statusBar_->text() : std::string{}; }
		std::optional<double> status_progress() const
		{
			return window->statusBar_ ? window->statusBar_->progress() : std::nullopt;
		}
		bool scanning() const { return window->scanning_; }
		// The commands the status bar ends with while a task shows.
		std::vector<CommandPtr> task_commands() const { return window->taskCommands_; }
		const ::ui::title_bar_ptr& title_bar() const { return window->titleBar_; }
		const ::ui::toolbar_ptr& caption_bar() const { return window->captionBar_; }
		const ::ui::toolbar_ptr& main_menu_bar() const { return window->mainMenuBar_; }
		std::vector<::ui::command_ptr> main_menu() { return window->main_menu(); }
		// Reads the window's settings, as attach does before it makes the window.
		void load_settings() { window->load_settings(); }
		void save_settings() const { window->save_settings(); }
		void set_update_state(const bool enabled, std::string available, const int minShowDay = 0,
		                      const bool firstRunEver = false)
		{
			window->checkForUpdates_ = enabled;
			window->availableVersion_ = std::move(available);
			window->minShowUpdateDay_ = minShowDay;
			window->firstRunEver_ = firstRunEver;
			window->refresh_commands();
		}
		bool check_for_updates() const { return window->checkForUpdates_; }
		const std::string& available_version() const { return window->availableVersion_; }
		int min_show_update_day() const { return window->minShowUpdateDay_; }
		bool first_run_ever() const { return window->firstRunEver_; }
		bool send_crash_reports() const { return window->sendCrashReports_; }
		void set_send_crash_reports(const bool send) { window->sendCrashReports_ = send; }
		bool new_version_available() const { return window->new_version_available(); }
		const std::vector<paths::Place>& places() const { return window->places_; }
		const std::vector<std::filesystem::path>& shortcuts() const { return window->shortcuts_; }
		void load_shortcuts() { window->load_shortcuts(); }
		const ::ui::status_bar_ptr& status_bar() const { return window->statusBar_; }
		bool bars_shown() const { return window->showBars_; }
		void begin_folder_scan(std::filesystem::path folder, const std::uint64_t generation)
		{
			window->folder_ = std::move(folder);
			*window->folderScanGeneration_ = generation;
			window->collection_.begin_load();
			window->scanning_ = true;
		}
		void finish_folder_scan(const std::uint64_t generation, const std::filesystem::path& folder,
		                        std::vector<files::FolderItem> items, const std::error_code error = {},
		                        const std::filesystem::path& initialItem = {})
		{
			window->finish_folder_scan(generation, folder, std::move(items), error, initialItem);
		}
		void set_photos_only(const bool filtered) { window->collection_.set_photos_only(filtered); }
		LoadState collection_load_state() const { return window->collection_.load_state(); }
		const std::filesystem::path& remembered_folder() const { return window->lastFolder_; }
		size_t collection_size() const { return window->collection_.items().size(); }

	private:
		// Gives window a recording frame to draw it, which the window keeps.
		static RecordingFrame& recording_frame(MainWindow& window)
		{
			auto frame = std::make_unique<RecordingFrame>(window);
			auto& recording = *frame;
			window.frame_ = std::move(frame);
			return recording;
		}
	};

	// Stands in for a frame's side of its drawn controls: it offers its elements to an input manager, which then
	// gives them the keyboard and the pointer as a frame's does.
	class TestControlHost final
	{
	public:
		class Elements final : public ::ui::frame_host
		{
		public:
			std::vector<::ui::element*> elements;
			void on_window_layout(render::measure_context&, core::sizei, bool) override {}
			void on_window_paint(render::draw_context&) override {}
			void visit_elements(core::function_ref<void(::ui::element&, core::pointi)> visit) override
			{
				for (auto* const element : elements)
					if (element) visit(*element, {});
			}
		};

		// Reached through the manager's const host, as a frame's tree is.
		mutable Elements tree;
		::ui::test::fake_measure_context measureContext;
		bool keyboard{};

		render::measure_context* measure() { return &measureContext; }
		void invalidate(core::recti) {}
		bool has_keyboard_focus() const { return keyboard; }
		void take_keyboard_focus() { keyboard = true; }
		void capture_pointer(bool) {}
		void set_cursor(::platform::cursor) {}
		core::pointi client_to_screen(const core::pointi loc) const { return loc; }
		void track_menu(core::recti, const std::vector<::ui::command_ptr>&) {}
		::ui::frame_ptr create_popup(::ui::frame_host&, const render::color_style&) { return nullptr; }
		::ui::frame_host* listener() const { return &tree; }
		void text_input(bool, core::recti) {}
		void caret_timer(bool, std::chrono::milliseconds) {}
		bool is_dialog() const { return false; }
		void close(bool) {}
	};
}
